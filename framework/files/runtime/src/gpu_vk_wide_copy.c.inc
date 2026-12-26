static int existing_wide(int base) {
    for (int i = 0; i < VK_WIDE_GAME_SURF; ++i)
        if (s_wide_fb[i] && s_wide_base[i] == base)
            return i;
    return -1;
}
static void wide_copy_region(VkCommandBuffer cb, VkImage source, VkImageLayout src_layout, VkImage target,
                             VkImageLayout dst_layout, VkImageAspectFlags aspect, int sx, int sy, int dx, int dy,
                             int width, int height) {
    VkImageCopy copy = {0};
    copy.srcSubresource = (VkImageSubresourceLayers){aspect, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.srcOffset = (VkOffset3D){sx * s_scale, sy * s_scale, 0};
    copy.dstOffset = (VkOffset3D){dx * s_scale, dy * s_scale, 0};
    copy.extent = (VkExtent3D){(uint32_t)(width * s_scale), (uint32_t)(height * s_scale), 1};
    p_vkCmdCopyImage(cb, source, src_layout, target, dst_layout, 1, &copy);
}
static void wide_transfer_depth(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = (VkImageSubresourceRange){DS_ASPECT, 0, 1, 0, 1};
    barrier.oldLayout = from;
    barrier.newLayout = to;
    const VkAccessFlags ds = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkPipelineStageFlags stages[2] = {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT};
    layout_access(from, &barrier.srcAccessMask, &stages[0]);
    layout_access(to, &barrier.dstAccessMask, &stages[1]);
    if (from == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        barrier.srcAccessMask = ds;
        stages[0] = tests;
    }
    if (to == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        barrier.dstAccessMask = ds;
        stages[1] = tests;
    }
    if (from == VK_IMAGE_LAYOUT_GENERAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        stages[0] = VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    if (to == VK_IMAGE_LAYOUT_GENERAL) {
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        stages[1] = VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    p_vkCmdPipelineBarrier(cb, stages[0], stages[1], 0, 0, NULL, 0, NULL, 1, &barrier);
}
static int vkb_wide_copy_frame(int src_base, int sy, int dst_base, int dy, int height) {
    int from = existing_wide(src_base);
    if (from < 0 || s_mask_set || s_mask_check || height < 1 || height > VRAM_H || sy < 0 || dy < 0 ||
        sy > VRAM_H - height || dy > VRAM_H - height || (src_base == dst_base && sy < dy + height && dy < sy + height))
        return 0;
    flush_tex_batch();
    flush_geometry();
    int to = wide_surf_for(dst_base);
    if (to < 0)
        return 0;
    const int same = from == to;
    VkCommandBuffer cb = begin_oneshot();
    if (s_ms_count > 1) {
        ms_surface(cb, from);
        if (!same)
            ms_surface(cb, to);
    }
    const int both = s_ms_surfaces[from].fb && s_ms_surfaces[to].fb;
    if (!both && s_ms_surfaces[from].fb)
        ms_copy_band(from, cb, 1, sy, height);
    VkMsSurface *a = &s_ms_surfaces[from], *b = &s_ms_surfaces[to];
    VkImage source = both ? a->color : s_wide_img[from], target = both ? b->color : s_wide_img[to];
    VkImage depth_a = both ? a->ds : s_wide_ds_img[from], depth_b = both ? b->ds : s_wide_ds_img[to];
    VkImageLayout *src = both ? &a->layout : &s_wide_layout[from], *dst = both ? &b->layout : &s_wide_layout[to];
    VkImageLayout reads = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  writes = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (same) {
        img_to(cb, source, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        img_barrier(cb, source, *src, reads, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT);
        *src = reads;
    } else {
        img_to(cb, source, src, reads);
        img_to(cb, target, dst, writes);
    }
    wide_transfer_depth(cb, depth_a, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, reads);
    if (!same)
        wide_transfer_depth(cb, depth_b, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, writes);
    wide_copy_region(cb, source, reads, target, writes, VK_IMAGE_ASPECT_COLOR_BIT, 0, sy, 0, dy, s_wide_w, height);
    wide_copy_region(cb, depth_a, reads, depth_b, writes, VK_IMAGE_ASPECT_DEPTH_BIT, 0, sy, 0, dy, s_wide_w, height);
    wide_copy_region(cb, depth_a, reads, depth_b, writes, VK_IMAGE_ASPECT_STENCIL_BIT, 0, sy, 0, dy, s_wide_w, height);
    wide_transfer_depth(cb, depth_a, reads, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    if (!same)
        wide_transfer_depth(cb, depth_b, writes, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    if (same) {
        img_barrier(cb, source, reads, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        *src = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    } else {
        img_to(cb, target, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        img_to(cb, source, src, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    if (both) {
        b->first = b->end ? SDL_min(b->first, dy) : dy;
        b->end = SDL_max(b->end, dy + height);
    } else if (b->fb)
        ms_copy_band(to, cb, 0, dy, height);
    end_oneshot(cb);
    const PsxCameraPresentBand *source_pose = psx_camera_present_find(s_present_bands[from],sy);
    if (source_pose && psx_camera_present_covers(*source_pose,sy,height)) {
        PsxCameraPresentBand pose = *source_pose;
        s_band_views[to][dy >= PSX_CAMERA_FRAME_ROWS] = s_band_views[from][sy >= PSX_CAMERA_FRAME_ROWS];
        pose.top = dy;
        if (pose.projection_top >= 0) pose.projection_top += dy - sy;
        psx_camera_present_store(s_present_bands[to],pose);
    } else psx_camera_present_forget(s_present_bands[to],dy,height);
    select_camera_view(s_wide_cur, s_da_y1);
    between_invalidate();
    return 1;
}
/* Copy disjoint stripes in memmove order when both rectangles address one image. */
static void wide_rows_in_place(VkCommandBuffer cb, VkImage color, VkImageLayout *layout, VkImage depth, int sx, int sy,
                               int dx, int dy, int width, int height) {
    img_to(cb, color, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    img_barrier(cb, color, *layout, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
    *layout = VK_IMAGE_LAYOUT_GENERAL;
    wide_transfer_depth(cb, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    const int vertical = sy != dy, span = vertical ? height : width, delta = vertical ? dy - sy : dx - sx;
    const int disjoint = abs(dx - sx) >= width || abs(dy - sy) >= height;
    const int max_span = disjoint ? span : abs(delta);
    for (int copied = 0; copied < span;) {
        int n = SDL_min(span - copied, max_span), offset = delta > 0 ? span - copied - n : copied;
        int x = vertical ? 0 : offset, y = vertical ? offset : 0, w = vertical ? width : n, h = vertical ? n : height;
        wide_copy_region(cb, color, *layout, color, *layout, VK_IMAGE_ASPECT_COLOR_BIT, sx + x, sy + y, dx + x, dy + y,
                         w, h);
        wide_copy_region(cb, depth, *layout, depth, *layout, VK_IMAGE_ASPECT_DEPTH_BIT, sx + x, sy + y, dx + x, dy + y,
                         w, h);
        wide_copy_region(cb, depth, *layout, depth, *layout, VK_IMAGE_ASPECT_STENCIL_BIT, sx + x, sy + y, dx + x,
                         dy + y, w, h);
        copied += n;
        if (copied < span) {
            VkMemoryBarrier order = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            order.srcAccessMask = order.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &order, 0,
                                   NULL, 0, NULL);
        }
    }
    wide_transfer_depth(cb, depth, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    img_barrier(cb, color, *layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    *layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}

static void vkb_wide_copy_rows(int base, int sx, int sy, int dx, int dy, int width, int height) {
    int i = existing_wide(base);
    if (i < 0 || s_mask_check || s_mask_set || sx < base || dx < base || width < 1 || width > VRAM_W || height < 1 ||
        height > VRAM_H || sy < 0 || dy < 0 || sy > VRAM_H - height || dy > VRAM_H - height)
        return;
    sx = sx - base + s_wide_offset;
    dx = dx - base + s_wide_offset;
    if (sx < 0 || dx < 0 || sx > s_wide_w - width || dx > s_wide_w - width || (sx == dx && sy == dy))
        return;
    flush_tex_batch();
    flush_geometry();
    VkMsSurface *m = &s_ms_surfaces[i];
    if (s_ms_count > 1 && !m->fb && !m->failed) {
        VkCommandBuffer init = begin_oneshot();
        ms_surface(init, i);
        end_oneshot(init);
    }
    const int multi = m->fb != VK_NULL_HANDLE;
    const int overlaps = abs(dx - sx) < width && abs(dy - sy) < height;
    VkRowCopy *temporary = overlaps ? row_copy_target(multi, width * s_scale, height * s_scale) : NULL;
    if (!temporary) {
        VkCommandBuffer cb = begin_oneshot();
        wide_rows_in_place(cb, multi ? m->color : s_wide_img[i], multi ? &m->layout : &s_wide_layout[i],
                           multi ? m->ds : s_wide_ds_img[i], sx, sy, dx, dy, width, height);
        if (multi) {
            m->first = m->end ? SDL_min(m->first, dy) : dy;
            m->end = SDL_max(m->end, dy + height);
        }
        end_oneshot(cb);
        between_invalidate();
        return;
    }
    VkImage scratch = multi ? temporary->color : s_scratch_img;
    VkImageLayout *scratch_layout = multi ? &temporary->color_layout : &s_scratch_layout;
    VkCommandBuffer cb = begin_oneshot();
    VkImage color = multi ? m->color : s_wide_img[i];
    VkImageLayout *layout = multi ? &m->layout : &s_wide_layout[i];
    img_to(cb, color, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    img_to(cb, scratch, scratch_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    wide_copy_region(cb, color, *layout, scratch, *scratch_layout, VK_IMAGE_ASPECT_COLOR_BIT, sx, sy, 0, 0, width,
                     height);
    img_to(cb, scratch, scratch_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    img_to(cb, color, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    wide_copy_region(cb, scratch, *scratch_layout, color, *layout, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, dx, dy, width,
                     height);
    VkImage depth = multi ? m->ds : s_wide_ds_img[i];
    wide_transfer_depth(cb, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    wide_transfer_depth(cb, temporary->depth, temporary->depth_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageAspectFlags aspects[] = {VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_ASPECT_STENCIL_BIT};
    for (int n = 0; n < 2; ++n)
        wide_copy_region(cb, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, temporary->depth,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspects[n], sx, sy, 0, 0, width, height);
    wide_transfer_depth(cb, temporary->depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    temporary->depth_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    wide_transfer_depth(cb, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    for (int n = 0; n < 2; ++n)
        wide_copy_region(cb, temporary->depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspects[n], 0, 0, dx, dy, width, height);
    wide_transfer_depth(cb, depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    img_to(cb, color, layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (multi) {
        m->first = m->end ? SDL_min(m->first, dy) : dy;
        m->end = SDL_max(m->end, dy + height);
    }
    end_oneshot(cb);
    between_invalidate();
}
static int vkb_wide_dump_full(uint32_t *out, int capacity, int *width, int *height, int base) {
    const int w = s_wide_w * s_scale;
    if (!out || w <= 0 || existing_wide(base) < 0)
        return 0;
    int rows = capacity > 0 ? SDL_min(capacity / w, VRAM_H * s_scale) : VRAM_H * s_scale;
    if (rows < 1)
        return 0;
    const int count = read_wide_scaled_rows(out, w * 4, base, 0, rows);
    if (!count)
        return 0;
    if (width)
        *width = w;
    if (height)
        *height = rows;
    return count;
}
