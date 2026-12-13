typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view, attachment;
    VkDescriptorSet set;
    VkImageLayout layout;
    int width, height, samples;
} VkSpriteDepth;
static VkSpriteDepth s_sprite_reads[2];
static VkDescriptorPool s_sprite_read_pool;
static void sprite_read_shutdown(void) {
    if (s_sprite_read_pool)
        p_vkDestroyDescriptorPool(s_dev, s_sprite_read_pool, NULL);
    s_sprite_read_pool = VK_NULL_HANDLE;
    for (int i = 0; i < 2; ++i) {
        VkSpriteDepth *d = &s_sprite_reads[i];
        if (d->view)
            p_vkDestroyImageView(s_dev, d->view, NULL);
        if (d->attachment)
            p_vkDestroyImageView(s_dev, d->attachment, NULL);
        if (d->image)
            p_vkDestroyImage(s_dev, d->image, NULL);
        if (d->memory)
            p_vkFreeMemory(s_dev, d->memory, NULL);
        *d = (VkSpriteDepth){0};
    }
}
static int sprite_read_image(VkSpriteDepth *d, int width, int height, int samples) {
    if (d->view && d->samples == samples && d->width == width && d->height == height)
        return 1;
    if (d->image)
        return 0;
    if (!s_sprite_read_pool) {
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}};
        VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 2;
        pool.poolSizeCount = 2;
        pool.pPoolSizes = sizes;
        if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_sprite_read_pool) != VK_SUCCESS)
            return 0;
    }
    if (!d->set) {
        VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = s_sprite_read_pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &s_dsl_retail;
        if (p_vkAllocateDescriptorSets(s_dev, &alloc, &d->set) != VK_SUCCESS)
            return 0;
    }
    if (!make_sample_image((VkSampleCountFlagBits)samples, s_ds_format, width, height,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_SAMPLED_BIT,
                           DS_ASPECT, &d->image, &d->memory, &d->attachment) ||
        !sampled_depth_view(d->image, &d->view))
        return 0;
    VkDescriptorImageInfo sampled = {s_samp, d->view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = d->set;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &sampled;
    p_vkUpdateDescriptorSets(s_dev, 1, &write, 0, NULL);
    d->width = width;
    d->height = height;
    d->samples = samples;
    return 1;
}
static void sprite_layout(VkCommandBuffer cb, VkImage image, VkImageLayout old, VkImageLayout next) {
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.oldLayout = old;
    barrier.newLayout = next;
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags ds = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkPipelineStageFlags a, b;
    layout_access(old, &barrier.srcAccessMask, &a);
    layout_access(next, &barrier.dstAccessMask, &b);
    if (old == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        a = tests;
        barrier.srcAccessMask = ds;
    }
    if (next == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        b = tests;
        barrier.dstAccessMask = ds;
    }
    if (old == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
        a = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    if (next == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
        b = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    p_vkCmdPipelineBarrier(cb, a, b, 0, 0, NULL, 0, NULL, 1, &barrier);
}
static void sprite_snapshot(VkCommandBuffer cb, int i, const TexVert *vertices, uint32_t count, float xoff, int top,
                            int bottom, TexPush *push) {
    push->grown[3] = 3;
    if (!s_sample_depth || top >= bottom)
        return;
    const int multi = s_ms_surfaces[i].fb != VK_NULL_HANDLE, samples = multi ? (int)s_ms_count : 1;
    if (multi && !s_ms_shading_supported)
        return;
    int x0 = s_wide_w, x1 = 0, y0 = bottom, y1 = top;
    for (uint32_t k = 0; k < count; ++k) {
        const float *v = vertices[k].v;
        if (!(v[21] > 0.f)) {
            x0 = 0;
            x1 = s_wide_w;
            y0 = top;
            y1 = bottom;
            break;
        }
        const float x = SDL_clamp(v[19] / v[21] + xoff, 0.f, (float)s_wide_w),
                    y = SDL_clamp(v[20] / v[21], (float)top, (float)bottom);
        x0 = SDL_min(x0, (int)floorf(x) - 1);
        x1 = SDL_max(x1, (int)ceilf(x) + 1);
        y0 = SDL_min(y0, (int)floorf(y) - 1);
        y1 = SDL_max(y1, (int)ceilf(y) + 1);
    }
    x0 = SDL_max(x0, 0);
    x1 = SDL_min(x1, s_wide_w);
    y0 = SDL_max(y0, top);
    y1 = SDL_min(y1, bottom);
    VkSpriteDepth *read = &s_sprite_reads[multi];
    if (x0 >= x1 || y0 >= y1 || !sprite_read_image(read, s_wide_w * s_scale, VRAM_H * s_scale, samples))
        return;
    VkImage src = multi ? s_ms_surfaces[i].ds : s_wide_ds_img[i];
    sprite_layout(cb, src, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    sprite_layout(cb, read->image, read->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy copy = {0};
    copy.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.srcOffset = copy.dstOffset = (VkOffset3D){x0 * s_scale, y0 * s_scale, 0};
    copy.extent = (VkExtent3D){(uint32_t)((x1 - x0) * s_scale), (uint32_t)((y1 - y0) * s_scale), 1};
    p_vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     1, &copy);
    sprite_layout(cb, read->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    read->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    sprite_layout(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    push->grown[3] = multi ? 2 : 1;
    push->grown[0] = samples;
    push->sky[3] = .2f;
    push->frame[0] = (float)(s_between_drawing ? 0 : s_off_y) + 120.f;
    push->frame[1] = SDL_max(1.f, s_view.focal_y);
    push->frame[2] = s_view.pitch_sin;
    push->frame[3] = s_view.pitch_cos;
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pl_tex, 1, 1, &read->set, 0, NULL);
}
