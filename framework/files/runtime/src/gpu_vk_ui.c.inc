/* The overlay loads the already composited image, including a movie or blank scanout. */
static VkRenderPass s_ui_pass;
static VkFormat s_ui_format;
static VkFramebuffer s_ui_fbs[8];
static int (*s_ui_visible)(void);
static PsxVkUiDraw s_ui_draw;
static PsxVkUiPrepare s_ui_prepare;
static uint64_t s_ui_prepared_frame, s_ui_prepared_cycle;
static int s_ui_prepared_ok, s_ui_width, s_ui_height;
static int s_ui_display_y, s_ui_aspect_num, s_ui_aspect_den;

static void ui_prepare_frame(int display_y, int force_4_3, int extra) {
    if (!s_ctx_ok || !s_ui_prepare)
        return;
    const uint64_t frame = (uint64_t)s_frame_idx + 1;
    const int aspect_num = force_4_3 ? 4 : s_aspect_num;
    const int aspect_den = force_4_3 ? 3 : s_aspect_den;
    int width = (int)s_sc_extent.width, height = (int)s_sc_extent.height;
    if (s_swapchain_stale || !width || !height) {
#ifdef PSX_SDL3
        SDL_GetWindowSizeInPixels(s_win, &width, &height);
#else
        SDL_Vulkan_GetDrawableSize(s_win, &width, &height);
#endif
    }
    const int visible = s_ui_visible && s_ui_visible();
    if (visible && s_ui_prepared_ok && s_ui_prepared_cycle == s_vk_cycle &&
        s_ui_display_y == display_y && s_ui_aspect_num == aspect_num && s_ui_aspect_den == aspect_den &&
        s_ui_width == width && s_ui_height == height && (extra || s_ui_prepared_frame == frame))
        return;
    s_ui_prepared_ok = 0;
    if (!visible || width <= 0 || height <= 0 || !present_retire(!extra))
        return;
    s_ui_prepared_frame = frame;
    s_ui_prepared_cycle = s_vk_cycle;
    s_ui_display_y = display_y;
    s_ui_aspect_num = aspect_num;
    s_ui_aspect_den = aspect_den;
    s_ui_width = width;
    s_ui_height = height;
#ifdef PSX_HAS_GAME_HOST
    if (display_y >= 0) {
        uint64_t sight = psx_game_crosshair_present_snapshot(display_y);
        if (sight) {
            VkOffset3D picture[2];
            letterbox(width, height, aspect_num, aspect_den, picture);
            sight = psx_game_crosshair_scale_snapshot(sight, picture[1].x - picture[0].x,
                                                      picture[1].y - picture[0].y, height);
        }
        psx_game_crosshair_use_snapshot(sight, 1);
    }
#endif
    s_ui_prepared_ok = s_ui_prepare(width, height);
#ifdef PSX_HAS_GAME_HOST
    if (display_y >= 0)
        psx_game_crosshair_use_snapshot(0, 0);
#endif
}

static void ui_release_framebuffers(void) {
    for (unsigned i = 0; i < sizeof s_ui_fbs / sizeof s_ui_fbs[0]; ++i) {
        if (s_ui_fbs[i])
            p_vkDestroyFramebuffer(s_dev, s_ui_fbs[i], NULL);
        s_ui_fbs[i] = VK_NULL_HANDLE;
    }
}

static int ui_prepare_pass(void) {
    if (s_ui_pass && s_ui_format == s_sc_format)
        return 1;
    VkAttachmentDescription color = {0};
    color.format = s_sc_format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference attachment = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {0};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &attachment;
    VkRenderPassCreateInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    VkRenderPass pass;
    if (p_vkCreateRenderPass(s_dev, &info, NULL, &pass) != VK_SUCCESS)
        return 0;
    if (s_ui_pass)
        p_vkDestroyRenderPass(s_dev, s_ui_pass, NULL);
    s_ui_pass = pass;
    s_ui_format = s_sc_format;
    return 1;
}

int vk_renderer_ui_info(PsxVkUiInfo *out) {
    vkrt_barrier();
    present_retire(1);
    if (!out || !s_ctx_ok || !s_swapchain || !ui_prepare_pass())
        return 0;
    *out = (PsxVkUiInfo){
        s_instance, s_phys, s_dev, s_queue, s_qfam, VK_FRAMES, s_sc_format, s_ui_pass, p_vkGetInstanceProcAddr};
    return 1;
}
void vk_renderer_ui_bind(int (*visible)(void), PsxVkUiPrepare prepare, PsxVkUiDraw draw) {
    vkrt_barrier();
    s_ui_prepare = prepare;
    s_ui_prepared_frame = 0;
    s_ui_prepared_ok = 0;
    s_ui_visible = visible;
    s_ui_draw = draw;
}
void vk_renderer_ui_wait(void) {
    vkrt_barrier();
    present_retire(1);
    if (s_dev)
        vk_require(p_vkDeviceWaitIdle(s_dev), "host UI shutdown");
}

static void ui_record(VkCommandBuffer cb, VkImage sc, uint32_t idx) {
    if (s_between_drawing && s_ui_visible && !s_ui_visible())
        return;
    if (!s_ui_prepared_ok || !s_ui_draw || s_ui_width != (int)s_sc_extent.width ||
        s_ui_height != (int)s_sc_extent.height || !ui_prepare_pass())
        return;
    if (!s_ui_fbs[idx]) {
        VkImageView view = present_image_view(idx);
        if (!view)
            return;
        VkFramebufferCreateInfo info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = s_ui_pass;
        info.attachmentCount = 1;
        info.pAttachments = &view;
        info.width = s_sc_extent.width;
        info.height = s_sc_extent.height;
        info.layers = 1;
        VkFramebuffer fb;
        if (p_vkCreateFramebuffer(s_dev, &info, NULL, &fb) != VK_SUCCESS)
            return;
        s_ui_fbs[idx] = fb;
    }
    img_barrier(cb, sc, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkRenderPassBeginInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = s_ui_pass;
    info.framebuffer = s_ui_fbs[idx];
    info.renderArea.extent = s_sc_extent;
    p_vkCmdBeginRenderPass(cb, &info, VK_SUBPASS_CONTENTS_INLINE);
    s_ui_draw(cb, s_ui_pass, s_sc_format);
    p_vkCmdEndRenderPass(cb);
    img_barrier(cb, sc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
}

static void ui_destroy(void) {
    s_ui_prepare = NULL;
    s_ui_prepared_frame = 0;
    s_ui_prepared_ok = 0;
    s_ui_visible = NULL;
    s_ui_draw = NULL;
    ui_release_framebuffers();
    if (s_ui_pass)
        p_vkDestroyRenderPass(s_dev, s_ui_pass, NULL);
    s_ui_pass = VK_NULL_HANDLE;
}
