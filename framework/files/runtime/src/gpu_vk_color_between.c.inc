/* The two endpoints contain the final shaded picture before the native UI. All users submit on the graphics queue. */
typedef struct {
    VkImage image;
    VkImageView view;
    VkDeviceMemory memory;
    VkFramebuffer framebuffer;
    VkDescriptorSet set;
    VkImageLayout layout;
    uint64_t cycle;
} VkColorEndpoint;
static VkColorEndpoint s_color_images[2];
static VkDescriptorPool s_color_pool;
static VkDescriptorSetLayout s_color_bindings;
static VkPipelineLayout s_color_layout;
static VkPipeline s_color_pipeline;
static VkShaderModule s_color_shader;
static uint64_t s_color_scene[VK_WIDE_GAME_SURF][2], s_color_serial, s_color_pending, s_color_saved;
static int s_color_current, s_color_valid, s_color_surface, s_color_top, s_color_height;
static void color_reset(void) {
    memset(s_color_scene, 0, sizeof s_color_scene);
    s_color_presented = s_color_saved = s_color_pending = 0;
    s_color_valid = 0;
    s_menu_source = MENU_UNKNOWN;
}
static void color_shutdown(void) {
    color_reset();
    if (s_color_pipeline)
        p_vkDestroyPipeline(s_dev, s_color_pipeline, NULL);
    if (s_color_shader)
        p_vkDestroyShaderModule(s_dev, s_color_shader, NULL);
    if (s_color_layout)
        p_vkDestroyPipelineLayout(s_dev, s_color_layout, NULL);
    if (s_color_pool)
        p_vkDestroyDescriptorPool(s_dev, s_color_pool, NULL);
    if (s_color_bindings)
        p_vkDestroyDescriptorSetLayout(s_dev, s_color_bindings, NULL);
    for (int i = 0; i < 2; ++i) {
        VkColorEndpoint *p = &s_color_images[i];
        if (p->framebuffer)
            p_vkDestroyFramebuffer(s_dev, p->framebuffer, NULL);
        if (p->view)
            p_vkDestroyImageView(s_dev, p->view, NULL);
        if (p->image)
            p_vkDestroyImage(s_dev, p->image, NULL);
        if (p->memory)
            p_vkFreeMemory(s_dev, p->memory, NULL);
        *p = (VkColorEndpoint){0};
    }
    s_color_pipeline = VK_NULL_HANDLE;
    s_color_shader = VK_NULL_HANDLE;
    s_color_layout = VK_NULL_HANDLE;
    s_color_bindings = VK_NULL_HANDLE;
    s_color_pool = VK_NULL_HANDLE;
}
static int color_resources(void) {
    if (s_color_pipeline)
        return 1;
    if (!pp_init_device_objects() || !pp_init_swapchain_objects())
        return 0;
    VkDescriptorSetLayoutBinding bindings[2];
    for (uint32_t i = 0; i < 2; ++i)
        bindings[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                                     VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dsl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 2;
    dsl.pBindings = bindings;
    if (p_vkCreateDescriptorSetLayout(s_dev, &dsl, NULL, &s_color_bindings) != VK_SUCCESS)
        goto failed;
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 2;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_color_pool) != VK_SUCCESS)
        goto failed;
    VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 8};
    VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &s_color_bindings;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &s_color_layout) != VK_SUCCESS)
        goto failed;
    for (int i = 0; i < 2; ++i) {
        VkColorEndpoint *p = &s_color_images[i];
        if (!make_image(s_sc_format, s_sc_extent.width, s_sc_extent.height,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                            VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, &p->image, &p->memory, &p->view))
            goto failed;
        VkFramebufferCreateInfo fb = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = s_pp_rp;
        fb.attachmentCount = 1;
        fb.pAttachments = &p->view;
        fb.width = s_sc_extent.width;
        fb.height = s_sc_extent.height;
        fb.layers = 1;
        if (p_vkCreateFramebuffer(s_dev, &fb, NULL, &p->framebuffer) != VK_SUCCESS)
            goto failed;
        VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = s_color_pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &s_color_bindings;
        if (p_vkAllocateDescriptorSets(s_dev, &alloc, &p->set) != VK_SUCCESS)
            goto failed;
    }
    for (int i = 0; i < 2; ++i) {
        VkDescriptorImageInfo images[2] = {
            {s_pp_near, s_color_images[1 - i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {s_pp_near, s_color_images[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        effect_descriptors(s_color_images[i].set, images);
    }
    s_color_shader = make_module(spv_between_colors_frag, spv_between_colors_frag_size);
    if (!s_color_shader)
        goto failed;
    s_color_pipeline = screen_pipeline(s_pp_vs, s_color_shader, s_color_layout, s_pp_rp, VK_SAMPLE_COUNT_1_BIT, NULL);
    if (s_color_pipeline)
        return 1;
failed:
    color_shutdown();
    return 0;
}
static int color_available(void) {
    return s_color_valid >= 2 || (s_color_valid && s_color_pending && s_color_saved != s_color_pending);
}
static uint64_t s_menu_serial;
static void menu_native(int source, int surface, int x, int y, int width, int height, int pin) {
    const int changed_inside_frame = s_color_pending == s_menu_serial &&
        (s_color_surface != surface || s_menu_x != x || s_color_top != y);
    if (changed_inside_frame || source != s_menu_source || width != s_menu_width ||
        height != s_color_height || pin != s_menu_pin) {
        s_color_valid = 0;
        s_color_saved = 0;
    }
    s_menu_source = source;
    s_menu_x = x;
    s_menu_width = width;
    s_menu_pin = pin;
    s_color_surface = surface;
    s_color_top = y;
    s_color_height = height;
    if (s_color_pending != s_menu_serial) {
        s_color_pending = s_menu_serial;
        s_vk_previous_cycle = s_color_valid ? s_color_images[s_color_current].cycle : 0;
        s_vk_current_cycle = s_vk_cycle;
        ++s_base_count;
    }
}

static int color_native(int surface, int top, int height) {
    if ((unsigned)surface >= VK_WIDE_GAME_SURF || top < 0 || height <= 0 || top + height > VRAM_H)
        return 0;
    const uint64_t serial = s_color_scene[surface][top >= VRAM_H / 2 || top >= height];
    if (!serial)
        return 0;
    if (s_color_height != height) {
        s_color_valid = 0;
        s_color_saved = 0;
    }
    s_color_surface = surface;
    s_color_top = top;
    s_color_height = height;
    if (s_color_pending != serial) {
        s_color_pending = serial;
        /* A skipped acquire has no saved image and cannot become the previous endpoint. */
        s_vk_previous_cycle = s_color_valid ? s_color_images[s_color_current].cycle : 0;
        s_vk_current_cycle = s_vk_cycle;
        ++s_base_count;
    }
    return s_color_pending != s_color_presented && color_available();
}
static int color_present(VkCommandBuffer cb, VkImage swap, uint32_t index, uint32_t frame, int surface, int top,
                         int height, int linear, float alpha) {
    if (!s_color_pending || !color_resources())
        return 0;
    if (s_color_pending != s_color_saved || !s_color_valid) {
        /* Count the native image once even if the first blend prepares it before the native swap. */
        const int endpoint = s_timing.extra ? timing_begin(cb) : -1;
        const int next = 1 - s_color_current;
        VkColorEndpoint *to = &s_color_images[next], *prior = &s_color_images[s_color_current];
        img_to(cb, prior->image, &prior->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        img_to(cb, to->image, &to->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkOffset3D dst[2];
        const int pin = surface < 0 && s_menu_pin;
        letterbox((int)s_sc_extent.width, (int)s_sc_extent.height, pin ? 4 : s_aspect_num, pin ? 3 : s_aspect_den, dst);
        s_pp_override = to->framebuffer;
        int good;
        if (surface < 0) {
            vram_to(cb,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            good = pp_draw(cb,index,frame,s_vram_view,linear,dst,s_menu_x/(float)VRAM_W,top/(float)VRAM_H,
                           (s_menu_x+s_menu_width)/(float)VRAM_W,(top+height)/(float)VRAM_H);
            vram_to(cb,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        } else {
            img_to(cb, s_wide_img[surface], &s_wide_layout[surface], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            good = ambient_present(cb,index,frame,surface,top,height,linear,dst) ||
                   pp_draw(cb,index,frame,s_wide_view[surface],linear,dst,0,top/(float)VRAM_H,1,(top+height)/(float)VRAM_H);
            img_to(cb, s_wide_img[surface], &s_wide_layout[surface], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }
        s_pp_override = VK_NULL_HANDLE;
        timing_end(cb,endpoint);
        if (!good)
            return 0;
        img_barrier(cb, to->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        to->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to->cycle = s_vk_current_cycle;
        s_color_saved = s_color_pending;
        s_color_current = next;
        if (s_color_valid < 2)
            ++s_color_valid;
    }
    const int requested_extra = alpha < 1;
    if (s_color_valid < 2)
        alpha = 1;
    VkFramebuffer fb = pp_framebuffer(index);
    if (!fb)
        return 0;
    VkClearValue black = {0};
    black.color.float32[3] = 1;
    VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = s_pp_rp;
    pass.framebuffer = fb;
    pass.renderArea.extent = s_sc_extent;
    pass.clearValueCount = 1;
    pass.pClearValues = &black;
    p_vkCmdBeginRenderPass(cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
    const struct {
        float alpha;
        int mode;
    } params = {alpha, s_menu_frame ? 1 : s_between_mode};
    effect_triangle(cb, s_color_pipeline, s_color_layout, s_color_images[s_color_current].set, &params, sizeof params,
                    pass.renderArea);
    p_vkCmdEndRenderPass(cb);
    s_between_drawing = alpha < 1;
    s_extra_alpha = alpha;
    s_color_submitting = !s_between_drawing && !s_extra_wait ? s_color_saved : 0;
    const int accepted = finish_present(cb, swap, index, frame);
    s_color_submitting = 0;
    s_between_drawing = 0;
    s_extra_alpha = 1;
    return accepted ? (requested_extra && alpha >= 1 ? 2 : 1) : -1;
}
