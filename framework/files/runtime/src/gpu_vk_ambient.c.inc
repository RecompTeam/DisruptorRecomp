/* Per-flight descriptors and shade targets are updated only after acquiring that slot's fence. */
#include "gpu_vk_light_graph.h"

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkFramebuffer fb;
    VkImageLayout layout;
    VkDescriptorSet shade_set, mix_set;
    uint32_t width, height;
} VkAmbientTarget;
typedef struct {
    float rect[4], span[4], projection[4], ao[4], fade[4], lens[4];
} VkAmbientParams;
static VkAmbientTarget s_ambient_targets[VK_FRAMES];
static VkRenderPass s_ambient_pass;
static VkDescriptorSetLayout s_ambient_dsl;
static VkPipelineLayout s_ambient_layout;
static VkDescriptorPool s_ambient_pool;
static VkPipeline s_ambient_shade[2], s_ambient_mix[2];
static VkFormat s_ambient_format;
static VkShaderModule s_ambient_mix_module[2];

static void ambient_free_target(VkAmbientTarget *t) {
    if (t->fb)
        p_vkDestroyFramebuffer(s_dev, t->fb, NULL);
    if (t->view)
        p_vkDestroyImageView(s_dev, t->view, NULL);
    if (t->image)
        p_vkDestroyImage(s_dev, t->image, NULL);
    if (t->memory)
        p_vkFreeMemory(s_dev, t->memory, NULL);
    t->fb = VK_NULL_HANDLE;
    t->view = VK_NULL_HANDLE;
    t->image = VK_NULL_HANDLE;
    t->memory = VK_NULL_HANDLE;
    t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    t->width = t->height = 0;
}
static void ambient_shutdown(void) {
    for (unsigned i = 0; i < VK_FRAMES; ++i)
        ambient_free_target(&s_ambient_targets[i]);
    for (unsigned i = 0; i < 2; ++i) {
        if (s_ambient_shade[i])
            p_vkDestroyPipeline(s_dev, s_ambient_shade[i], NULL);
        if (s_ambient_mix[i])
            p_vkDestroyPipeline(s_dev, s_ambient_mix[i], NULL);
        if (s_ambient_mix_module[i])
            p_vkDestroyShaderModule(s_dev, s_ambient_mix_module[i], NULL);
        s_ambient_shade[i] = s_ambient_mix[i] = VK_NULL_HANDLE;
        s_ambient_mix_module[i] = VK_NULL_HANDLE;
    }
    if (s_ambient_pool)
        p_vkDestroyDescriptorPool(s_dev, s_ambient_pool, NULL);
    if (s_ambient_layout)
        p_vkDestroyPipelineLayout(s_dev, s_ambient_layout, NULL);
    if (s_ambient_dsl)
        p_vkDestroyDescriptorSetLayout(s_dev, s_ambient_dsl, NULL);
    if (s_ambient_pass)
        p_vkDestroyRenderPass(s_dev, s_ambient_pass, NULL);
    s_ambient_pool = VK_NULL_HANDLE;
    s_ambient_dsl = VK_NULL_HANDLE;
    s_ambient_layout = VK_NULL_HANDLE;
    s_ambient_pass = VK_NULL_HANDLE;
}
static VkRenderPass color_pass(VkFormat format) {
    VkAttachmentDescription color = {0};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {0};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkRenderPassCreateInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    VkRenderPass pass;
    return p_vkCreateRenderPass(s_dev, &info, NULL, &pass) == VK_SUCCESS ? pass : VK_NULL_HANDLE;
}
static int ambient_resources(int multi) {
    if (!pp_init_device_objects() || !pp_init_swapchain_objects())
        return 0;
    if (!s_ambient_pass) {
        s_ambient_pass = color_pass(VK_FORMAT_R8G8B8A8_UNORM);
        if (!s_ambient_pass)
            goto fail;
        VkDescriptorSetLayoutBinding bindings[3] = {0};
        for (unsigned i = 0; i < 3; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        VkDescriptorSetLayoutCreateInfo dsl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dsl.bindingCount = 3;
        dsl.pBindings = bindings;
        if (p_vkCreateDescriptorSetLayout(s_dev, &dsl, NULL, &s_ambient_dsl) != VK_SUCCESS)
            goto fail;
        VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_FRAMES * 6};
        VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = VK_FRAMES * 2;
        pool.poolSizeCount = 1;
        pool.pPoolSizes = &size;
        if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_ambient_pool) != VK_SUCCESS)
            goto fail;
        VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = s_ambient_pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &s_ambient_dsl;
        for (unsigned i = 0; i < VK_FRAMES; ++i)
            if (p_vkAllocateDescriptorSets(s_dev, &alloc, &s_ambient_targets[i].shade_set) != VK_SUCCESS ||
                p_vkAllocateDescriptorSets(s_dev, &alloc, &s_ambient_targets[i].mix_set) != VK_SUCCESS)
                goto fail;
        VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(VkAmbientParams)};
        VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &s_ambient_dsl;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &range;
        if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &s_ambient_layout) != VK_SUCCESS)
            goto fail;
        for (unsigned i = 0; i < 2; ++i) {
            VkShaderModule shader = i ? make_module(spv_ambient_ms_frag, spv_ambient_ms_frag_size)
                                      : make_module(spv_ambient_frag, spv_ambient_frag_size);
            if (!shader)
                goto fail;
            s_ambient_shade[i] =
                screen_pipeline(s_pp_vs, shader, s_ambient_layout, s_ambient_pass, VK_SAMPLE_COUNT_1_BIT, NULL);
            p_vkDestroyShaderModule(s_dev, shader, NULL);
            if (!s_ambient_shade[i])
                goto fail;
        }
    }
    if (s_ambient_format != s_sc_format) {
        for (unsigned i = 0; i < 2; ++i) {
            if (s_ambient_mix[i])
                p_vkDestroyPipeline(s_dev, s_ambient_mix[i], NULL);
            s_ambient_mix[i] = VK_NULL_HANDLE;
        }
        s_ambient_format = s_sc_format;
    }
    if (!s_ambient_mix_module[multi])
        s_ambient_mix_module[multi] = multi ? make_module(spv_ambient_compose_ms_frag, spv_ambient_compose_ms_frag_size)
                                            : make_module(spv_ambient_compose_frag, spv_ambient_compose_frag_size);
    if (!s_ambient_mix[multi] && s_ambient_mix_module[multi])
        s_ambient_mix[multi] = screen_pipeline(s_pp_vs, s_ambient_mix_module[multi], s_ambient_layout, s_pp_rp,
                                              VK_SAMPLE_COUNT_1_BIT, NULL);
    return s_ambient_mix[multi] != VK_NULL_HANDLE;
fail:
    ambient_shutdown();
    return vk_die("ambient shader resources unavailable");
}
static int ambient_target(VkAmbientTarget *t, uint32_t width, uint32_t height) {
    if (t->fb && t->width == width && t->height == height)
        return 1;
    VkAmbientTarget next = {0};
    if (!make_image(VK_FORMAT_R8G8B8A8_UNORM, (int)width, (int)height,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                    &next.image, &next.memory, &next.view))
        return 0;
    VkFramebufferCreateInfo info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = s_ambient_pass;
    info.attachmentCount = 1;
    info.pAttachments = &next.view;
    info.width = width;
    info.height = height;
    info.layers = 1;
    VkFramebuffer fb;
    if (p_vkCreateFramebuffer(s_dev, &info, NULL, &fb) != VK_SUCCESS) {
        ambient_free_target(&next);
        return 0;
    }
    next.fb = fb;
    next.width = width;
    next.height = height;
    next.shade_set = t->shade_set;
    next.mix_set = t->mix_set;
    ambient_free_target(t);
    *t = next;
    return 1;
}
static void depth_to_sample(VkCommandBuffer cb, VkImage image, int read) {
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    const VkImageLayout attachment = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        sampled = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    const VkAccessFlags writes =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkPipelineStageFlags stages =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    barrier.oldLayout = read ? attachment : sampled;
    barrier.newLayout = read ? sampled : attachment;
    barrier.srcAccessMask = read ? writes : VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = read ? VK_ACCESS_SHADER_READ_BIT : writes;
    p_vkCmdPipelineBarrier(cb, read ? stages : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           read ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : stages, 0, 0, NULL, 0, NULL, 1, &barrier);
}
static VkImageView sampled_depth_view(VkImage image, VkImageView *cached) {
    if (!*cached) {
        VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.format = s_ds_format;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        VkImageView view;
        if (p_vkCreateImageView(s_dev, &info, NULL, &view) != VK_SUCCESS)
            return VK_NULL_HANDLE;
        *cached = view;
    }
    return *cached;
}
static void effect_descriptors(VkDescriptorSet set, const VkDescriptorImageInfo *images, unsigned count) {
    VkWriteDescriptorSet writes[3] = {0};
    for (unsigned i = 0; i < count; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    p_vkUpdateDescriptorSets(s_dev, count, writes, 0, NULL);
}
static void effect_triangle(VkCommandBuffer cb, VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet set,
                            const void *params, uint32_t bytes, VkRect2D rect) {
    VkViewport vp = {
        (float)rect.offset.x, (float)rect.offset.y, (float)rect.extent.width, (float)rect.extent.height, 0, 1};
    p_vkCmdSetViewport(cb, 0, 1, &vp);
    p_vkCmdSetScissor(cb, 0, 1, &rect);
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    p_vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, bytes, params);
    p_vkCmdDraw(cb, 3, 1, 0, 0);
}

static int ambient_present(VkCommandBuffer cb, uint32_t index, uint32_t frame, int i, int y, int h, int linear,
                           const VkOffset3D dst[2]) {
    const PsxCameraPresentBand *pose = psx_camera_present_find(s_present_bands[i],y);
    const int warp = pose && pose->teleport_warp && psx_camera_present_contains(*pose,y,h);
    if (pose && (pose->top != y || pose->height != h)) pose = NULL;
    const int probe_view = psx_ddgi_vk_probe_view();
    const int shade = !warp && (s_ambient_view || probe_view || (s_ambient_on && s_ambient_strength > 0.0f));
    if (!s_geometry_corrected || !s_sample_depth || (!s_lighting_on && !shade))
        return 0;
    VkAmbientTarget *t = &s_ambient_targets[frame];
    VkRect2D screen = {{dst[0].x, dst[0].y}, {(uint32_t)(dst[1].x - dst[0].x), (uint32_t)(dst[1].y - dst[0].y)}};
    const int dw = (int)screen.extent.width, dh = (int)screen.extent.height;
    const int multi = s_ms_surfaces[i].fb != VK_NULL_HANDLE;
    if (dw <= 0 || dh <= 0 || !ambient_resources(multi))
        return 0;
    PsxAoGrid grid = psx_ao_grid(dw, dh, shade && !s_ambient_view && !probe_view);
    if (shade && !ambient_target(t, grid.width, grid.height)) {
        if ((grid.width == dw && grid.height == dh) || !ambient_target(t, dw, dh))
            return 0;
        grid = (PsxAoGrid){dw, dh};
    }
    const float ao_grid[] = {(float)grid.width / dw, (float)grid.height / dh};
    VkFramebuffer fb = pp_framebuffer(index);
    if (!fb)
        return 0;
    VkImage depth = multi ? s_ms_surfaces[i].ds : s_wide_ds_img[i];
    VkImageView view = sampled_depth_view(depth, multi ? &s_ms_surfaces[i].depth_view : &s_wide_depth_only[i]);
    if (!view)
        return 0;
    const float w = (float)(s_wide_w * s_scale), height = (float)(VRAM_H * s_scale);
    const int mode = s_ambient_view ? s_ambient_view + 1 : 1;
    const PsxCameraProjection lens = pose && pose->fx > 1.f && pose->fy > 1.f
        ? gpu_scene_lens(pose->mode,(float)s_wide_w,pose->horizon,pose->fx,pose->fy)
        : vk_view_lens();
    const GpuSceneLighting light = gpu_scene_lighting(lens,w*.5f,(y+h*.5f)*s_scale,s_scale,
        pose ? pose->horizon : 0.f,s_ambient_radius,s_ambient_on || s_ambient_view ? s_ambient_strength : 0.f,warp);
    VkAmbientParams params = {{0},
                              {1.0f / w, 1.0f / height, (float)mode, 0},
                              {0}, {0}, {s_ambient_fade[0], s_ambient_fade[1], s_ambient_tilt, 0}, {0}};
    vk_surface_uv(params.rect, 0, y, s_wide_w, h, s_wide_w, VRAM_H);
    memcpy(params.projection,light.projection,sizeof params.projection);
    memcpy(params.ao,light.ao,sizeof params.ao);
    memcpy(params.lens,light.view,sizeof params.lens);
    if (params.projection[0] <= 1 || params.projection[1] <= 1)
        params.projection[0] = params.projection[1] = 160.0f * s_scale;
    depth_to_sample(cb, depth, 1);
    VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    if (shade) {
        img_to(cb, t->image, &t->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkDescriptorImageInfo shade_images[] = {
            {s_pp_near, view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {s_pp_near, s_wide_view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        effect_descriptors(t->shade_set, shade_images, 2);
        pass.renderPass = s_ambient_pass;
        pass.framebuffer = t->fb;
        pass.renderArea.extent = (VkExtent2D){(uint32_t)grid.width, (uint32_t)grid.height};
        p_vkCmdBeginRenderPass(cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
        effect_triangle(cb, s_ambient_shade[multi], s_ambient_layout, t->shade_set, &params, sizeof params,
                        pass.renderArea);
        p_vkCmdEndRenderPass(cb);
        img_to(cb, t->image, &t->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    const int lit = s_lighting_on && render_lighting(cb, index, frame, i, y, h, screen, s_wide_view[i], view,
                                                     shade ? t->view : VK_NULL_HANDLE, shade ? mode : 0, linear, &light,
                                                     params.rect, ao_grid);
    if (lit || !shade) {
        depth_to_sample(cb, depth, 0);
        return lit;
    }
    const VkDescriptorImageInfo mix_images[] = {
        {linear ? s_pp_lin : s_pp_near, s_wide_view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {s_pp_near, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {s_pp_near, view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
    effect_descriptors(t->mix_set, mix_images, 3);
    params.span[0] = (float)dst[0].x;
    params.span[1] = (float)dst[0].y;
    params.span[3] = 0;
    params.projection[0] = ao_grid[0];
    params.projection[1] = ao_grid[1];
    params.projection[2] = s_scale / w;
    params.projection[3] = s_scale / height;
    VkClearValue black = {0};
    black.color.float32[3] = 1;
    pass.renderPass = s_pp_rp;
    pass.framebuffer = fb;
    pass.renderArea.extent = s_sc_extent;
    pass.clearValueCount = 1;
    pass.pClearValues = &black;
    p_vkCmdBeginRenderPass(cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
    effect_triangle(cb, s_ambient_mix[multi], s_ambient_layout, t->mix_set, &params, sizeof params, screen);
    p_vkCmdEndRenderPass(cb);
    depth_to_sample(cb, depth, 0);
    return 1;
}
