/* Multisampling belongs to the presentation mirror. The resolved single-sample image is also the mode-switch source. */
typedef struct {
    VkImage color, ds;
    VkDeviceMemory color_mem, ds_mem;
    VkImageView color_view, ds_view, depth_view, stencil_view;
    VkFramebuffer fb;
    VkImageLayout layout;
    int first, end, failed;
} VkMsSurface;

static void depth_to_sample(VkCommandBuffer cb, VkImage image, int read);
static VkImageView sampled_depth_view(VkImage image, VkImageView *cached);
static void depth_attachment_barrier(VkCommandBuffer cb, VkImage image) {
    const VkPipelineStageFlags stages =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, stages, stages, 0, 0, NULL, 0, NULL, 1, &barrier);
}
static VkImageView stencil_sampling_view(VkImage image, VkImageView *existing) {
    if (!*existing) {
        VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.format = s_ds_format;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
        if (p_vkCreateImageView(s_dev, &info, NULL, existing) != VK_SUCCESS)
            *existing = VK_NULL_HANDLE;
    }
    return *existing;
}

typedef struct {
    VkImage color, depth;
    VkDeviceMemory color_mem, depth_mem;
    VkImageLayout color_layout, depth_layout;
    int width, height, samples;
} VkRowCopy;
static VkRowCopy s_rows[2];
static void row_copy_free(VkRowCopy *s) {
    if (s->color)
        p_vkDestroyImage(s_dev, s->color, NULL);
    if (s->depth)
        p_vkDestroyImage(s_dev, s->depth, NULL);
    if (s->color_mem)
        p_vkFreeMemory(s_dev, s->color_mem, NULL);
    if (s->depth_mem)
        p_vkFreeMemory(s_dev, s->depth_mem, NULL);
    *s = (VkRowCopy){0};
}
static void ms_drop_scratch(void) {
    for (int i = 0; i < 2; ++i)
        row_copy_free(&s_rows[i]);
}
static VkRowCopy *row_copy_target(int multi, int width, int height) {
    VkRowCopy *kept = &s_rows[multi];
    const int samples = multi ? (int)s_ms_count : 1;
    if (kept->depth && kept->width >= width && kept->height >= height && kept->samples == samples)
        return kept;
    VkRowCopy next = {
        .width = SDL_max(width, kept->width), .height = SDL_max(8, SDL_max(height, kept->height)), .samples = samples};
    VkImageUsageFlags use = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!make_sample_image((VkSampleCountFlagBits)samples, s_ds_format, next.width, next.height,
                           use | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, DS_ASPECT, &next.depth, &next.depth_mem,
                           NULL) ||
        (multi && !make_sample_image(s_ms_count, VK_FORMAT_R8G8B8A8_UNORM, next.width, next.height,
                                     use | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &next.color,
                                     &next.color_mem, NULL))) {
        row_copy_free(&next);
        return NULL;
    }
    if (kept->depth) {
        gpu_sync();
        row_copy_free(kept);
    }
    *kept = next;
    return kept;
}
static VkMsSurface s_ms_surfaces[VK_WIDE_MAX_SURF];
static VkDescriptorPool s_ms_pool;
static VkDescriptorSetLayout s_ms_bindings;
static VkDescriptorSet s_ms_sources[VK_WIDE_MAX_SURF][2];
static VkPipelineLayout s_ms_seed_layout;
static VkPipeline s_ms_seed[2][2];
static int s_ms_checked_count, s_ms_checked_shading;

static void ms_drop(VkMsSurface *m) {
    if (m->fb)
        p_vkDestroyFramebuffer(s_dev, m->fb, NULL);
    if (m->color_view)
        p_vkDestroyImageView(s_dev, m->color_view, NULL);
    if (m->stencil_view)
        p_vkDestroyImageView(s_dev, m->stencil_view, NULL);
    if (m->depth_view)
        p_vkDestroyImageView(s_dev, m->depth_view, NULL);
    if (m->ds_view)
        p_vkDestroyImageView(s_dev, m->ds_view, NULL);
    if (m->color)
        p_vkDestroyImage(s_dev, m->color, NULL);
    if (m->ds)
        p_vkDestroyImage(s_dev, m->ds, NULL);
    if (m->color_mem)
        p_vkFreeMemory(s_dev, m->color_mem, NULL);
    if (m->ds_mem)
        p_vkFreeMemory(s_dev, m->ds_mem, NULL);
    *m = (VkMsSurface){0};
}

static void ms_free_surface(int i) {
    ms_drop(&s_ms_surfaces[i]);
}

static void ms_shutdown(void) {
    for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
        ms_free_surface(i);
    for (int shading = 0; shading < 2; ++shading)
        for (int depth = 0; depth < 2; ++depth)
            for (int i = 0; i < PIPE_CACHE_N; ++i) {
                VkPipeline *p = &s_multisample_pipes[shading][depth][i];
                if (*p)
                    p_vkDestroyPipeline(s_dev, *p, NULL);
                *p = VK_NULL_HANDLE;
            }
    for (int copy = 0; copy < 2; ++copy)
        for (int mask = 0; mask < 2; ++mask) {
            if (s_ms_seed[copy][mask])
                p_vkDestroyPipeline(s_dev, s_ms_seed[copy][mask], NULL);
            s_ms_seed[copy][mask] = VK_NULL_HANDLE;
        }
    if (s_ms_pool)
        p_vkDestroyDescriptorPool(s_dev, s_ms_pool, NULL);
    if (s_ms_seed_layout)
        p_vkDestroyPipelineLayout(s_dev, s_ms_seed_layout, NULL);
    if (s_ms_bindings)
        p_vkDestroyDescriptorSetLayout(s_dev, s_ms_bindings, NULL);
    s_ms_bindings = VK_NULL_HANDLE;
    if (s_ms_pass)
        p_vkDestroyRenderPass(s_dev, s_ms_pass, NULL);
    s_ms_seed_layout = VK_NULL_HANDLE;
    s_ms_pool = VK_NULL_HANDLE;
    s_ms_pass = VK_NULL_HANDLE;
    s_ms_count = VK_SAMPLE_COUNT_1_BIT;
    s_ms_drawing = s_ms_shading = 0;
}

/* Mode changes copy color and reconstruct bit-15 stencil before retiring the previous target. */
static void ms_copy_band(int i, VkCommandBuffer cb, int to_single, int first, int rows) {
    VkMsSurface *m = &s_ms_surfaces[i];
    VkImage src = to_single ? m->color : s_wide_img[i], dst = to_single ? s_wide_img[i] : m->color;
    VkImageLayout *src_layout = to_single ? &m->layout : &s_wide_layout[i],
                  *dst_layout = to_single ? &s_wide_layout[i] : &m->layout;
    img_to(cb, src, src_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    img_to(cb, dst, dst_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    color_self_barrier(cb, dst);
    VkImage source_depth = to_single ? m->ds : s_wide_ds_img[i];
    depth_to_sample(cb, source_depth, 1);
    depth_attachment_barrier(cb, to_single ? s_wide_ds_img[i] : m->ds);
    VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = to_single ? s_world_pass : s_ms_pass;
    pass.framebuffer = to_single ? s_wide_fb[i] : m->fb;
    pass.renderArea.extent = (VkExtent2D){(uint32_t)(s_wide_w * s_scale), (uint32_t)(VRAM_H * s_scale)};
    p_vkCmdBeginRenderPass(cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport = {0, 0, (float)pass.renderArea.extent.width, (float)pass.renderArea.extent.height, 0, 1};
    p_vkCmdSetViewport(cb, 0, 1, &viewport);
    VkRect2D band = {{0, first * s_scale}, {(uint32_t)(s_wide_w * s_scale), (uint32_t)(rows * s_scale)}};
    p_vkCmdSetScissor(cb, 0, 1, &band);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_ms_seed_layout, 0, 1, &s_ms_sources[i][to_single],
                              0, NULL);
    for (int bit = 0; bit < 2; ++bit) {
        const int constants[] = {bit, (int)s_ms_count};
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_ms_seed[to_single][bit]);
        p_vkCmdPushConstants(cb, s_ms_seed_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof constants, constants);
        p_vkCmdDraw(cb, 3, 1, 0, 0);
    }
    p_vkCmdEndRenderPass(cb);
    depth_to_sample(cb, source_depth, 0);
}

static void ms_copy(int i, VkCommandBuffer cb, int to_single) {
    ms_copy_band(i, cb, to_single, 0, VRAM_H);
}
static int ms_resources(VkSampleCountFlagBits samples) {
    if (!world_render_pass(samples, 1, &s_ms_pass))
        return 0;
    VkDescriptorSetLayoutBinding bindings[3];
    for (uint32_t j = 0; j < 3; ++j)
        bindings[j] = (VkDescriptorSetLayoutBinding){j, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                                     VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo bind_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bind_info.bindingCount = 3;
    bind_info.pBindings = bindings;
    if (p_vkCreateDescriptorSetLayout(s_dev, &bind_info, NULL, &s_ms_bindings) != VK_SUCCESS)
        return 0;
    VkDescriptorPoolSize descriptors = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_WIDE_MAX_SURF * 6};
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = descriptors.descriptorCount;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &descriptors;
    if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_ms_pool) != VK_SUCCESS)
        return 0;
    const VkDescriptorSetLayout layouts[] = {s_ms_bindings, s_ms_bindings};
    VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = s_ms_pool;
    alloc.descriptorSetCount = 2;
    alloc.pSetLayouts = layouts;
    for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
        if (p_vkAllocateDescriptorSets(s_dev, &alloc, s_ms_sources[i]) != VK_SUCCESS)
            return 0;
    VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 2 * sizeof(int)};
    VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &s_ms_bindings;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &s_ms_seed_layout) != VK_SUCCESS)
        return 0;
    VkShaderModule vertex = make_module(spv_present_vert, spv_present_vert_size);
    VkShaderModule fragments[] = {make_module(spv_ms_seed_frag, spv_ms_seed_frag_size),
                                  make_module(spv_ms_retire_frag, spv_ms_retire_frag_size)};
    int ok = vertex && fragments[0] && fragments[1];
    for (int copy = 0; ok && copy < 2; ++copy)
        for (int bit = 0; ok && bit < 2; ++bit) {
            VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
            ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
            ds.stencilTestEnable = VK_TRUE;
            ds.front.compareOp = VK_COMPARE_OP_ALWAYS;
            ds.front.passOp = VK_STENCIL_OP_REPLACE;
            ds.front.writeMask = ds.front.compareMask = 1;
            ds.front.reference = (uint32_t)bit;
            ds.back = ds.front;
            s_ms_seed[copy][bit] =
                screen_pipeline(vertex, fragments[copy], s_ms_seed_layout, copy ? s_world_pass : s_ms_pass,
                                copy ? VK_SAMPLE_COUNT_1_BIT : samples, &ds);
            ok = s_ms_seed[copy][bit] != VK_NULL_HANDLE;
        }
    if (vertex)
        p_vkDestroyShaderModule(s_dev, vertex, NULL);
    for (int i = 0; i < 2; ++i)
        if (fragments[i])
            p_vkDestroyShaderModule(s_dev, fragments[i], NULL);
    return ok;
}

static VkResult ms_supported_counts(VkSampleCountFlags *supported) {
    if (!s_sample_depth) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkImageFormatProperties color, ds;
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkResult result = p_vkGetPhysicalDeviceImageFormatProperties(
        s_phys, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        usage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0, &color);
    if (result != VK_SUCCESS) return result;
    result = p_vkGetPhysicalDeviceImageFormatProperties(
        s_phys, s_ds_format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        usage | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 0, &ds);
    if (result == VK_SUCCESS) *supported = color.sampleCounts & ds.sampleCounts;
    return result;
}

static void ms_apply(void) {
    const int asked = s_geometry_corrected ? s_ms_asked : 1;
    if (asked == s_ms_checked_count && s_ms_shading_asked == s_ms_checked_shading)
        return;
    s_ms_checked_count = asked;
    s_ms_checked_shading = s_ms_shading_asked;
    int wanted = 1;
    VkSampleCountFlags supported;
    if (asked > 1 && ms_supported_counts(&supported) == VK_SUCCESS) {
        for (wanted = asked; wanted > 1 && !(supported & wanted); wanted /= 2) {
        }
    }
    const int shading = wanted > 1 && s_ms_shading_supported && s_ms_shading_asked;
    if (wanted == (int)s_ms_count && shading == s_ms_shading)
        return;
    flush_tex_batch();
    flush_geometry();
    if (wanted == (int)s_ms_count) {
        s_ms_shading = shading;
        return;
    }
    if (s_ms_count > 1) {
        for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
            if (s_ms_surfaces[i].fb) {
                VkCommandBuffer cb = begin_oneshot();
                ms_copy(i, cb, 1);
                end_oneshot(cb);
            }
        gpu_sync();
        ms_drop_scratch();
        sprite_read_shutdown();
        ms_shutdown();
    }
    if (wanted > 1) {
        if (!ms_resources((VkSampleCountFlagBits)wanted)) {
            ms_shutdown();
            vk_log("multisampling unavailable");
            return;
        }
        s_ms_count = (VkSampleCountFlagBits)wanted;
        s_ms_shading = shading;
    }
    fprintf(stdout, "psxrecomp: vulkan: display samples %d, per-sample shading %d\n", (int)s_ms_count, s_ms_shading);
}

static int ms_bind_sources(int i) {
    VkMsSurface *m = &s_ms_surfaces[i];
    for (int copy = 0; copy < 2; ++copy) {
        VkImage depth = copy ? m->ds : s_wide_ds_img[i];
        VkImageView depth_view = sampled_depth_view(depth, copy ? &m->depth_view : &s_wide_depth_only[i]);
        VkImageView stencil = stencil_sampling_view(depth, copy ? &m->stencil_view : &s_wide_stencil_only[i]);
        if (!depth_view || !stencil)
            return 0;
        VkDescriptorImageInfo images[] = {
            {s_samp, copy ? m->color_view : s_wide_view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {s_samp, depth_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {s_samp, stencil, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet writes[3] = {0};
        for (uint32_t j = 0; j < 3; ++j)
            writes[j] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                               .dstSet = s_ms_sources[i][copy],
                                               .dstBinding = j,
                                               .descriptorCount = 1,
                                               .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               .pImageInfo = &images[j]};
        p_vkUpdateDescriptorSets(s_dev, 3, writes, 0, NULL);
    }
    return 1;
}

static int ms_surface(VkCommandBuffer cb, int i) {
    VkMsSurface *m = &s_ms_surfaces[i];
    if (m->fb)
        return 1;
    if (m->failed)
        return 0;
    const int w = s_wide_w * s_scale, h = VRAM_H * s_scale;
    if (!make_sample_image(s_ms_count, VK_FORMAT_R8G8B8A8_UNORM, w, h,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, &m->color, &m->color_mem, &m->color_view) ||
        !make_sample_image(s_ms_count, s_ds_format, w, h,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | (s_sample_depth ? VK_IMAGE_USAGE_SAMPLED_BIT : 0),
                           DS_ASPECT, &m->ds, &m->ds_mem, &m->ds_view))
        goto fail;
    VkImageView views[] = {m->color_view, m->ds_view};
    VkFramebufferCreateInfo info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = s_ms_pass;
    info.attachmentCount = 2;
    info.pAttachments = views;
    info.width = w;
    info.height = h;
    info.layers = 1;
    VkFramebuffer fb;
    if (p_vkCreateFramebuffer(s_dev, &info, NULL, &fb) != VK_SUCCESS)
        goto fail;
    m->fb = fb;
    if (!ms_bind_sources(i))
        goto fail;
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = m->ds;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                           1, &barrier);
    const VkClearDepthStencilValue clear = {1.0f, 0};
    p_vkCmdClearDepthStencilImage(cb, m->ds, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1,
                                  &barrier.subresourceRange);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 0,
                           NULL, 0, NULL, 1, &barrier);
    ms_copy(i, cb, 0);
    return 1;
fail:
    ms_free_surface(i);
    m->failed = 1;
    vk_log("using single-sample mirror after multisample allocation failure");
    return 0;
}

static VkFramebuffer wide_draw_target(VkCommandBuffer cb, int i, int first, int end) {
    s_visual_pass = 1;
    s_ms_drawing = s_ms_count > 1 && ms_surface(cb, i);
    if (!s_ms_drawing) {
        img_to(cb, s_wide_img[i], &s_wide_layout[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        return s_wide_fb[i];
    }
    VkMsSurface *m = &s_ms_surfaces[i];
    first = SDL_max(0, first);
    end = SDL_min(VRAM_H, end);
    if (first < end) {
        m->first = m->end ? SDL_min(first, m->first) : first;
        m->end = SDL_max(end, m->end);
    }
    img_to(cb, m->color, &m->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    return m->fb;
}

static void ms_resolve_in(VkCommandBuffer cb, int i) {
    VkMsSurface *m = &s_ms_surfaces[i];
    if (!m->fb || m->end <= m->first)
        return;
    img_to(cb, m->color, &m->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    /* Consecutive resolves can target the same band without a layout transition between them. */
    if (s_wide_layout[i] == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
        img_barrier(cb, s_wide_img[i], s_wide_layout[i], s_wide_layout[i],
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    else img_to(cb, s_wide_img[i], &s_wide_layout[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageResolve region = {0};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1;
    region.dstSubresource = region.srcSubresource;
    region.srcOffset.y = region.dstOffset.y = m->first * s_scale;
    region.extent = (VkExtent3D){(uint32_t)(s_wide_w * s_scale), (uint32_t)((m->end - m->first) * s_scale), 1};
    p_vkCmdResolveImage(cb, m->color, m->layout, s_wide_img[i], s_wide_layout[i], 1, &region);
    m->first = m->end = 0;
}
static void ms_resolve(int i) {
    if (!s_ms_surfaces[i].fb || s_ms_surfaces[i].end <= s_ms_surfaces[i].first)
        return;
    VkCommandBuffer cb = begin_oneshot();
    ms_resolve_in(cb, i);
    end_oneshot(cb);
}
