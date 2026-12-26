/* A live resize migrates both the displayed surfaces and the canonical colour and stencil before publishing any handle.
 */
enum { SCALE_PAIRS = 1 + VK_WIDE_MAX_SURF * 2 };
typedef struct {
    VkMsSurface before, after;
    VkImageView stencil, depth;
    VkDescriptorSet source;
    int index, multi, width;
} VkScalePair;
typedef struct {
    VkDescriptorSetLayout bindings;
    VkDescriptorPool pool;
    VkPipelineLayout layout;
    VkShaderModule vertex, fragment[2];
    VkPipeline pipeline[2][2];
    VkScalePair pairs[SCALE_PAIRS];
    int count;
    VkImage scratch;
    VkDeviceMemory scratch_memory;
    VkImageView scratch_view;
} VkScaleMove;
static int scale_device_limit(void) {
    VkPhysicalDeviceProperties props;
    p_vkGetPhysicalDeviceProperties(s_phys, &props);
    int limit = (int)props.limits.maxImageDimension2D / SDL_max(s_wide_w, VRAM_W);
    VkDeviceSize heap = 0;
    for (uint32_t i = 0; i < s_memprops.memoryHeapCount; ++i)
        if (s_memprops.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            heap = SDL_max(heap, s_memprops.memoryHeaps[i].size);
    while (limit > 1 && heap && (VkDeviceSize)VRAM_W * VRAM_H * limit * limit * 24 > heap / 2)
        --limit;
    return SDL_clamp(limit, 1, 32);
}
int vk_renderer_internal_scale_live_capable(void) {
    vkrt_barrier();
    return s_ready && s_ctx_ok && s_sample_depth;
}
static void scale_drop(VkScaleMove *move) {
    if (move->pool)
        p_vkDestroyDescriptorPool(s_dev, move->pool, NULL);
    for (int i = 0; i < move->count; ++i) {
        VkScalePair *p = &move->pairs[i];
        ms_drop(&p->after);
        if (p->stencil)
            p_vkDestroyImageView(s_dev, p->stencil, NULL);
        if (p->depth)
            p_vkDestroyImageView(s_dev, p->depth, NULL);
    }
    for (int multi = 0; multi < 2; ++multi) {
        for (int bit = 0; bit < 2; ++bit)
            if (move->pipeline[multi][bit])
                p_vkDestroyPipeline(s_dev, move->pipeline[multi][bit], NULL);
        if (move->fragment[multi])
            p_vkDestroyShaderModule(s_dev, move->fragment[multi], NULL);
    }
    if (move->vertex)
        p_vkDestroyShaderModule(s_dev, move->vertex, NULL);
    if (move->layout)
        p_vkDestroyPipelineLayout(s_dev, move->layout, NULL);
    if (move->bindings)
        p_vkDestroyDescriptorSetLayout(s_dev, move->bindings, NULL);
    if (move->scratch_view)
        p_vkDestroyImageView(s_dev, move->scratch_view, NULL);
    if (move->scratch)
        p_vkDestroyImage(s_dev, move->scratch, NULL);
    if (move->scratch_memory)
        p_vkFreeMemory(s_dev, move->scratch_memory, NULL);
}
static int scale_resources(VkScaleMove *move, int scale) {
    VkDescriptorSetLayoutBinding bindings[3];
    for (uint32_t i = 0; i < 3; ++i)
        bindings[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                                     VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 3;
    info.pBindings = bindings;
    if (p_vkCreateDescriptorSetLayout(s_dev, &info, NULL, &move->bindings) != VK_SUCCESS)
        return 0;
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SCALE_PAIRS * 3};
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = SCALE_PAIRS;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &move->pool) != VK_SUCCESS)
        return 0;
    VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &move->bindings;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &move->layout) != VK_SUCCESS)
        return 0;
    move->vertex = make_module(spv_present_vert, spv_present_vert_size);
    return move->vertex &&
           make_image(VK_FORMAT_R8G8B8A8_UNORM, VRAM_W * scale, VRAM_H * scale,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, &move->scratch, &move->scratch_memory, &move->scratch_view);
}
static VkMsSurface scale_source(int index, int multi) {
    if (multi)
        return s_ms_surfaces[index];
    if (index < 0)
        return (VkMsSurface){.color = s_vram_img,
                             .ds = s_ds_img,
                             .color_mem = s_vram_mem,
                             .ds_mem = s_ds_mem,
                             .color_view = s_vram_view,
                             .ds_view = s_ds_view,
                             .fb = s_fbo,
                             .layout = s_vram_layout};
    return (VkMsSurface){.color = s_wide_img[index],
                         .ds = s_wide_ds_img[index],
                         .color_mem = s_wide_mem[index],
                         .ds_mem = s_wide_ds_mem[index],
                         .color_view = s_wide_view[index],
                         .ds_view = s_wide_ds_view[index],
                         .depth_view = s_wide_depth_only[index],
                         .stencil_view = s_wide_stencil_only[index],
                         .fb = s_wide_fb[index],
                         .layout = s_wide_layout[index]};
}
static int scale_allocate(VkScaleMove *move, int index, int multi, int factor) {
    VkScalePair *p = &move->pairs[move->count++];
    p->before = scale_source(index, multi);
    p->index = index;
    p->multi = multi;
    p->width = index < 0 ? VRAM_W : s_wide_w;
    VkMsSurface *dst = &p->after;
    const int w = p->width * factor, h = VRAM_H * factor;
    VkSampleCountFlagBits samples = multi ? s_ms_count : VK_SAMPLE_COUNT_1_BIT;
    VkImageUsageFlags color =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    color |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!make_sample_image(samples, VK_FORMAT_R8G8B8A8_UNORM, w, h, color, VK_IMAGE_ASPECT_COLOR_BIT, &dst->color,
                           &dst->color_mem, &dst->color_view) ||
        !make_sample_image(samples, s_ds_format, w, h,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           DS_ASPECT, &dst->ds, &dst->ds_mem, &dst->ds_view))
        return 0;
    if (index >= 0 &&
        (!sampled_depth_view(dst->ds, &dst->depth_view) || !stencil_sampling_view(dst->ds, &dst->stencil_view)))
        return 0;
    VkRenderPass pass = multi ? s_ms_pass : s_world_pass;
    VkImageView attachments[] = {dst->color_view, dst->ds_view};
    VkFramebufferCreateInfo fb = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass;
    fb.attachmentCount = 2;
    fb.pAttachments = attachments;
    fb.width = (uint32_t)w;
    fb.height = (uint32_t)h;
    fb.layers = 1;
    if (p_vkCreateFramebuffer(s_dev, &fb, NULL, &dst->fb) != VK_SUCCESS)
        return 0;
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = s_ds_format;
    view.image = p->before.ds;
    view.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    if (p_vkCreateImageView(s_dev, &view, NULL, &p->stencil) != VK_SUCCESS ||
        !sampled_depth_view(p->before.ds, &p->depth))
        return 0;
    VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = move->pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &move->bindings;
    if (p_vkAllocateDescriptorSets(s_dev, &alloc, &p->source) != VK_SUCCESS)
        return 0;
    VkDescriptorImageInfo images[] = {{s_samp, p->before.color_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                      {s_samp, p->depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                                      {s_samp, p->stencil, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[3] = {0};
    for (uint32_t i = 0; i < 3; ++i)
        writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                           .dstSet = p->source,
                                           .dstBinding = i,
                                           .descriptorCount = 1,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                           .pImageInfo = &images[i]};
    p_vkUpdateDescriptorSets(s_dev, 3, writes, 0, NULL);
    if (!move->fragment[multi])
        move->fragment[multi] = multi ? make_module(spv_resize_ms_frag, spv_resize_ms_frag_size)
                                      : make_module(spv_resize_frag, spv_resize_frag_size);
    if (!move->fragment[multi])
        return 0;
    for (int bit = 0; bit < 2; ++bit)
        if (!move->pipeline[multi][bit]) {
            VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            ds.depthTestEnable = ds.depthWriteEnable = ds.stencilTestEnable = VK_TRUE;
            ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
            ds.front = (VkStencilOpState){
                VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 1, 1,
                (uint32_t)bit};
            ds.back = ds.front;
            move->pipeline[multi][bit] =
                screen_pipeline(move->vertex, move->fragment[multi], move->layout, pass, samples, &ds);
            if (!move->pipeline[multi][bit])
                return 0;
        }
    return 1;
}
static void scale_record(VkScaleMove *move, VkScalePair *p, VkCommandBuffer cb, int factor) {
    VkMsSurface *src = &p->before, *dst = &p->after;
    img_to(cb, src->color, &src->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    depth_to_sample(cb, src->ds, 1);
    img_to(cb, dst->color, &dst->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = dst->ds;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 0,
                           NULL, 0, NULL, 1, &barrier);
    VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = p->multi ? s_ms_pass : s_world_pass;
    pass.framebuffer = dst->fb;
    pass.renderArea.extent = (VkExtent2D){(uint32_t)(p->width * factor), (uint32_t)(VRAM_H * factor)};
    p_vkCmdBeginRenderPass(cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = {0, 0, (float)pass.renderArea.extent.width, (float)pass.renderArea.extent.height, 0, 1};
    p_vkCmdSetViewport(cb, 0, 1, &vp);
    p_vkCmdSetScissor(cb, 0, 1, &pass.renderArea);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, move->layout, 0, 1, &p->source, 0, NULL);
    for (int bit = 0; bit < 2; ++bit) {
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, move->pipeline[p->multi][bit]);
        const int n = p->multi ? (int)s_ms_count : 1;
        for (int sample = 0; sample < n; ++sample) {
            int data[] = {s_scale, factor, bit, sample};
            p_vkCmdPushConstants(cb, move->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof data, data);
            p_vkCmdDraw(cb, 3, 1, 0, 0);
        }
    }
    p_vkCmdEndRenderPass(cb);
    dst->first = src->first;
    dst->end = src->end;
}
static void scale_publish(VkScalePair *p) {
    VkMsSurface *s = &p->after;
    const int i = p->index;
    if (i < 0) {
        s_vram_img = s->color;
        s_vram_mem = s->color_mem;
        s_vram_view = s->color_view;
        s_vram_layout = s->layout;
        s_ds_img = s->ds;
        s_ds_mem = s->ds_mem;
        s_ds_view = s->ds_view;
        s_fbo = s->fb;
    } else if (p->multi)
        s_ms_surfaces[i] = *s;
    else {
        s_wide_img[i] = s->color;
        s_wide_mem[i] = s->color_mem;
        s_wide_view[i] = s->color_view;
        s_wide_layout[i] = s->layout;
        s_wide_ds_img[i] = s->ds;
        s_wide_ds_mem[i] = s->ds_mem;
        s_wide_ds_view[i] = s->ds_view;
        s_wide_depth_only[i] = s->depth_view;
        s_wide_stencil_only[i] = s->stencil_view;
        s_wide_fb[i] = s->fb;
    }
    *s = (VkMsSurface){0};
    p_vkDestroyImageView(s_dev, p->stencil, NULL);
    p->stencil = VK_NULL_HANDLE;
    p_vkDestroyImageView(s_dev, p->depth, NULL);
    p->depth = VK_NULL_HANDLE;
    ms_drop(&p->before);
}
int vk_renderer_set_internal_scale_live(int asked) {
    vkrt_barrier();
    if (!vk_renderer_internal_scale_live_capable() || asked < 1)
        return 0;
    const int factor = SDL_min(asked, scale_device_limit());
    if (factor == s_scale)
        return factor;
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    pack_flush();
    for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
        if (s_ms_surfaces[i].fb)
            ms_resolve(i);
    VkScaleMove move = {0};
    if (!scale_resources(&move, factor) || !scale_allocate(&move, -1, 0, factor))
        goto failed;
    for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
        if (s_wide_fb[i]) {
            if (!scale_allocate(&move, i, 0, factor))
                goto failed;
            if (s_ms_surfaces[i].fb && !scale_allocate(&move, i, 1, factor))
                goto failed;
        }
    gpu_sync();
    for (int j = 0; j < move.count; ++j)
        move.pairs[j].before = scale_source(move.pairs[j].index, move.pairs[j].multi);
    VkCommandBuffer cb = begin_oneshot();
    for (int j = 0; j < move.count; ++j)
        scale_record(&move, &move.pairs[j], cb, factor);
    end_oneshot(cb);
    gpu_sync();
    for (int j = 0; j < move.count; ++j)
        scale_publish(&move.pairs[j]);
    p_vkDestroyImageView(s_dev, s_scratch_view, NULL);
    p_vkDestroyImage(s_dev, s_scratch_img, NULL);
    p_vkFreeMemory(s_dev, s_scratch_mem, NULL);
    s_scratch_img = move.scratch;
    s_scratch_mem = move.scratch_memory;
    s_scratch_view = move.scratch_view;
    s_scratch_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    move.scratch = VK_NULL_HANDLE;
    move.scratch_view = VK_NULL_HANDLE;
    move.scratch_memory = VK_NULL_HANDLE;
    VkDescriptorImageInfo source = {s_samp, s_vram_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = s_ds_pack;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &source;
    p_vkUpdateDescriptorSets(s_dev, 1, &write, 0, NULL);
    for (int i = 0; i < VK_WIDE_MAX_SURF; ++i)
        if (s_ms_surfaces[i].fb)
            ms_bind_sources(i);
    sprite_read_shutdown();
    ms_drop_scratch();
    s_scale = factor;
    between_invalidate();
    scale_drop(&move);
    return factor;
failed:
    scale_drop(&move);
    return 0;
}
