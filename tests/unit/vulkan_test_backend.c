/* Build the production backend in this translation unit so the test can sample the actual attachments. */
#include "vulkan_test_backend.h"
#include <stdint.h>

static int s_no_adapter, s_test_staging_failure, s_test_vram_shader;
static int test_staging_blocked(uint64_t bytes);
#include "gpu_vk_renderer.c"

int vk_renderer_test_context_unavailable(void) { return s_no_adapter; }

int vk_renderer_test_supports_samples(int count) {
    vkrt_barrier();
    VkSampleCountFlags supported;
    const VkResult result = ms_supported_counts(&supported);
    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED) return 0;
    if (result != VK_SUCCESS) return -1;
    return (supported & count) != 0;
}
int vk_renderer_test_samples(int base_x) {
    vkrt_barrier();
    const int i = existing_wide(base_x);
    if (i < 0) return 0;
    return s_ms_surfaces[i].fb ? (int)s_ms_count : 1;
}

static StagingCacheEntry *busy_upload;
static uint64_t failed_size;
static int test_staging_blocked(uint64_t bytes) {
    if (!s_test_staging_failure) return 0;
    if (s_test_staging_failure > 0) {
        if (bytes != (uint64_t)1024 * 257 * (s_test_staging_failure == 1 ? 2 : 4)) return 0;
        if (!busy_upload->busy) return 0;
        failed_size = bytes;
        s_test_staging_failure = -1;
        return 1;
    }
    if (s_test_staging_failure == -1) {
        if (busy_upload->busy) return 1;
        s_test_staging_failure = -2;
    }
    if (bytes == failed_size) s_test_staging_failure = 0;
    return 0;
}

int vk_renderer_test_fail_staging(int allocation) {
    vkrt_barrier();
    const int remaining = s_test_staging_failure;
    if (allocation) {
        VkBuffer buffer;
        VkDeviceMemory memory;
        void *mapping;
        gpu_sync();
        if (!make_staging(4, &buffer, &memory, &mapping)) return -1;
        busy_upload = NULL;
        for (int i = 0; i < STAGING_CACHE_MAX; ++i)
            if (s_staging_cache[i].buf == buffer && s_staging_cache[i].mem == memory)
                busy_upload = &s_staging_cache[i];
        if (!busy_upload) {
            free_staging(buffer, memory);
            return -1;
        }
        VkCommandBuffer cb = begin_oneshot();
        vram_to(cb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const VkBufferImageCopy pixel = {.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent={1,1,1}};
        p_vkCmdCopyImageToBuffer(cb, s_vram_img, s_vram_layout, buffer, 1, &pixel);
        end_oneshot(cb);
        defer_staging(buffer, memory);
    }
    s_test_staging_failure = allocation;
    return remaining;
}

static void read_wide_probes(VkCommandBuffer cb, int surface, VkBuffer buffer, VkDeviceSize offset,
                             const VkOffset2D *points, unsigned count, VkImageAspectFlags aspect) {
    const VkImageLayout target = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const VkImage ds = s_wide_ds_img[surface];
    wide_transfer_depth(cb, ds, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, target);
    img_to(cb, s_wide_img[surface], &s_wide_layout[surface], target);
    /* Each probe stores RGBA followed by one depth or stencil value at a four-byte-aligned offset. */
    for (unsigned i = 0; i < count; ++i) {
        VkBufferImageCopy pixel = {.bufferOffset = offset + 8u * i,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageOffset = {points[i].x * s_scale, points[i].y * s_scale, 0}, .imageExtent = {1, 1, 1}};
        p_vkCmdCopyImageToBuffer(cb, s_wide_img[surface], target, buffer, 1, &pixel);
        pixel.bufferOffset += 4;
        pixel.imageSubresource.aspectMask = aspect;
        p_vkCmdCopyImageToBuffer(cb, ds, target, buffer, 1, &pixel);
    }
    wide_transfer_depth(cb, ds, target, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

/* A clear stencil tag must restore the Z of the visible face, even when painter order puts blue behind red. */
int vk_renderer_test_prior_layer(void) {
    const int surface = wide_surf_for(VK_INTERMEDIATE_BASE);
    if (surface < 0 || s_ms_count != 1 || !effects_depth()) return 0;
    vkb_wide_clear(VK_INTERMEDIATE_BASE, 0, 64, 0);
    gpu_sync();
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *pixels;

    VkHistoryVertex vertices[] = {
        {.geo = {.r=1, .visual_x=0,  .visual_y=0,  .visual_w=1, .visual_z=.25f}},
        {.geo = {.r=1, .visual_x=64, .visual_y=0,  .visual_w=1, .visual_z=.25f}},
        {.geo = {.r=1, .visual_x=0,  .visual_y=64, .visual_w=1, .visual_z=.25f}},
        {.geo = {.b=1, .visual_x=16, .visual_y=0,  .visual_w=1, .visual_z=.75f}},
        {.geo = {.b=1, .visual_x=64, .visual_y=0,  .visual_w=1, .visual_z=.75f}},
        {.geo = {.b=1, .visual_x=16, .visual_y=64, .visual_w=1, .visual_z=.75f}},
    };
    GpuTemporalTriangle faces[2] = {{.world = 1}, {.world = 1}};
    for (int face = 0; face < 2; ++face) {
        for (int corner = 0; corner < 3; ++corner) {
            const Vert v = vertices[3 * face + corner].geo;
            faces[face].x[corner] = v.visual_x;
            faces[face].y[corner] = v.visual_y;
            faces[face].depth[corner] = 16.f / (1.f - v.visual_z);
        }
    }
    VkHistoryCommand draw = {.count = 2, .semi = -1, .right = 64, .end = 64};
    const PsxViewRotation view = psx_view_rotation(0, 0, s_wide_w * .5f, 120.f, 160.f, 160.f);
    const PsxCameraPresentBand camera = {.mode = PSX_CAMERA_LEGACY, .valid = 1, .fx = 160.f, .fy = 160.f};
    VkRecordedScene scene = {.active = 1, .width = s_wide_w, .height = 64, .world = 2, .nc = 1, .nt = 2,
        .view = view, .camera = camera,
        .commands = {&draw, sizeof draw}, .vertices = {vertices, sizeof vertices}, .triangles = {faces, sizeof faces}};
    int gone[] = {1, 1};

    const unsigned slot = s_frame_idx % VK_FRAMES;
    VkReplayBuffer *storage = &s_replay_buffers[slot];
    if (!replay_buffer(storage, sizeof vertices) || !make_staging(24, &buffer, &memory, &pixels)) return 0;
    projection_reset(s_projected_replay[slot]);
    VkCommandBuffer cb = begin_oneshot();
    wide_pass_for(cb, surface, 0, 63);
    const VkOffset2D points[] = {{8, 8}, {24, 8}, {30, 8}};
    /* A prior color draw must preserve existing depth wherever the uncovered-depth pass does not mark it. */
    const VkClearAttachment occupied = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .clearValue = {.depthStencil = {.125f, 0}}};
    const VkClearRect occupied_pixel = {{{points[2].x * s_scale, points[2].y * s_scale}, {1, 1}}, 0, 1};
    p_vkCmdClearAttachments(cb, 1, &occupied, 1, &occupied_pixel);

    const VkRecordedScene saved_last = s_last_scene, saved_now = s_now_scene;
    const GpuTemporalBuffer saved_gone = s_gone_buf, saved_from = s_old_from_buf, saved_to = s_old_to_buf;
    const int saved_world_depth = s_world_depth_on, saved_departed = s_motion_stats.departed_faces;
    s_last_scene = scene;
    s_now_scene = (VkRecordedScene){.active = 1, .width = s_wide_w, .height = 64, .view = view, .camera = camera};
    s_gone_buf = (GpuTemporalBuffer){gone, sizeof gone};
    s_old_from_buf = s_old_to_buf = (GpuTemporalBuffer){faces, sizeof faces};
    s_world_depth_on = 1;
    s_motion_stats.departed_faces = 2;
    const VkRect2D region = {{0, 0}, {(uint32_t)(s_wide_w * s_scale), 64u * s_scale}};
    const VkViewport viewport = {0, 0, (float)(s_wide_w * s_scale), (float)(VRAM_H * s_scale), 0, 1};
    replay_scene_layers(cb, storage, .5f, 0, region, &viewport);
    s_motion_stats.departed_faces = saved_departed;
    s_world_depth_on = saved_world_depth;
    s_old_to_buf = saved_to;
    s_old_from_buf = saved_from;
    s_gone_buf = saved_gone;
    s_now_scene = saved_now;
    s_last_scene = saved_last;
    p_vkCmdEndRenderPass(cb);
    read_wide_probes(cb, surface, buffer, 0, points, 3, VK_IMAGE_ASPECT_DEPTH_BIT);
    readback_to_host(cb, buffer);
    end_oneshot(cb);
    gpu_sync();
    int ok = 1;
    const float expected_depth[] = {.25f, .75f, .125f};
    for (int i = 0; i < 3; ++i) {
        const uint8_t *rgba = (const uint8_t *)pixels + i * 8;
        const int channel = i == 0 ? 0 : 2;
        float z;
        if (s_ds_format == VK_FORMAT_D24_UNORM_S8_UINT) {
            uint32_t bits;
            memcpy(&bits, rgba+4, 4);
            z = (bits & 0xffffffu)/16777215.f;
        } else memcpy(&z, rgba+4, 4);
        if (rgba[channel] != 248 || rgba[2 - channel] || rgba[1] || !(fabsf(z - expected_depth[i]) < .00001f)) {
            fprintf(stderr, "Prior probe at %d,%d: RGB %u,%u,%u, depth %f, expected depth %f\n",
                    points[i].x, points[i].y, rgba[0], rgba[1], rgba[2], z, expected_depth[i]);
            ok = 0;
        }
    }
    free_staging(buffer, memory);
    s_prior_depth_count = s_prior_covered_count = 0;
    return ok;
}

int vk_renderer_test_replay_sprite_mask(void) {
    const int width = 400, margin = 40, x = margin + 144, y = 44, height = 64;
    const uint16_t texels[] = {0x001f, 0x801f, 0x7c00};
    vkb_wide_configure(width, margin);
    const int surface = wide_surf_for(VK_INTERMEDIATE_BASE);
    if (surface < 0 || s_ms_count != 1 || !effects_depth()) return 0;
    vkb_wide_clear(VK_INTERMEDIATE_BASE, 0, height, 0);
    vkb_wide_clear(VK_INTERMEDIATE_BASE, y, 4, 0x83e0);
    vkb_vram_transfer_in(640, 32, 3, 1, texels);
    flush_cpu_upload();
    gpu_sync();

    const int corners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {0, 1}, {1, 1}};
    const float depths[] = {100.f, 180.f};
    for (int sprite = 0; sprite < 2; ++sprite) {
        for (int vertex = 0; vertex < 6; ++vertex) {
            TexVert *v = &s_tmap[6 * sprite + vertex];
            *v = (TexVert){0};
            v->v[19] = (float)(x + 12 * corners[vertex][0]);
            v->v[20] = (float)(y + 8 * corners[vertex][1]);
            v->v[21] = 1.f;
            v->v[23] = 1.f - 16.f / depths[sprite];
            v->v[24] = 2.f;
            v->v[25] = v->v[26] = 1.f;
            /* Raw 15-bit PSX texture, clamped to the red or blue texel. */
            v->v[2] = v->v[14] = v->v[16] = (float)(sprite * 2);
            v->v[3] = v->v[15] = v->v[17] = 32.f;
            v->v[8] = 640.f;
            v->v[12] = 2.f;
            v->v[13] = 1.f;
        }
    }

    VkBuffer buffer;
    VkDeviceMemory memory;
    void *pixels;
    if (!make_staging(32, &buffer, &memory, &pixels)) return 0;
    VkCommandBuffer cb = begin_oneshot();
    VkRecordedScene scene = {.width = width, .height = height};
    const VkTileMask footprint = recorded_footprint(0, 12);
    const int texture = recorded_texture(&scene, cb, &footprint);
    if (texture < 0) {
        fprintf(stderr, "Could not record the held sprite texture\n");
        end_oneshot(cb);
        free_staging(buffer, memory);
        return 0;
    }

    const VkHistoryCommand near_sprite = {.count = 2, .textured = 1, .texture = texture, .held = 1, .semi = -1,
        .mask = 1, .check = 1, .right = width, .end = height};
    VkHistoryCommand far_sprite = near_sprite;
    far_sprite.first = 2;
    far_sprite.mask = far_sprite.check = 0;
    const int saved_depth_read = s_sprite_depth_read;
    s_sprite_depth_read = 0;
    const VkOffset2D points[] = {{x + 4, y + 2}, {x + 4, y + 6}};
    wide_pass_for(cb, surface, 0, height - 1);
    replay_draw_range(cb, &scene, &near_sprite, CURRENT_SCENE, (VkProjectedRange){s_tbuf, 0, s_tmap, 6}, NULL);
    p_vkCmdEndRenderPass(cb);
    read_wide_probes(cb, surface, buffer, 0, points, 2, VK_IMAGE_ASPECT_STENCIL_BIT);

    wide_pass_for(cb, surface, 0, height - 1);
    replay_draw_range(cb, &scene, &far_sprite, CURRENT_SCENE,
                      (VkProjectedRange){s_tbuf, 6 * sizeof(TexVert), s_tmap + 6, 6}, NULL);
    p_vkCmdEndRenderPass(cb);
    s_sprite_depth_read = saved_depth_read;
    read_wide_probes(cb, surface, buffer, 16, points, 2, VK_IMAGE_ASPECT_STENCIL_BIT);
    readback_to_host(cb, buffer);
    end_oneshot(cb);
    gpu_sync();

    const struct { const char *probe; uint8_t rgb[3]; unsigned mask; } expected[] = {
        {"masked half after near sprite",   {0, 255, 0}, 1},
        {"unmasked half after near sprite", {255, 0, 0}, 1},
        {"masked half after far sprite",   {0, 0, 255}, 0},
        {"unmasked half after far sprite", {255, 0, 0}, 1},
    };
    int ok = 1;
    for (unsigned i = 0; i < SDL_arraysize(expected); ++i) {
        const uint8_t *sample = (const uint8_t *)pixels + i * 8;
        if (!memcmp(sample, expected[i].rgb, 3) && (sample[4] & 1u) == expected[i].mask) continue;
        fprintf(stderr, "Held sprite replay, %s: RGB %u,%u,%u mask %u, expected %u,%u,%u mask %u\n",
                expected[i].probe, sample[0], sample[1], sample[2], sample[4] & 1u,
                expected[i].rgb[0], expected[i].rgb[1], expected[i].rgb[2], expected[i].mask);
        ok = 0;
    }
    recorded_clear(&scene);
    free_staging(buffer, memory);
    return ok;
}

/* Four distinct physical rows, with magenta on both sides of a one-pixel display band. */
int vk_renderer_test_present_strip(void) {
    const int previous = s_scale;
    if (vk_renderer_set_internal_scale_live(4) != 4) return 0;
    static const unsigned colors[] = {5, 1, 2, 4, 7, 5};
    VkCommandBuffer cb = begin_oneshot();
    begin_geo_pass(cb);
    for (int i = 0; i < 6; ++i) {
        VkClearAttachment attachment = {.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT};
        for (int channel = 0; channel < 3; ++channel)
            attachment.clearValue.color.float32[channel] = (float)((colors[i] >> channel) & 1u);
        const VkClearRect row = {{{0, 240*4-1+i}, {320*4, 1}}, 0, 1};
        p_vkCmdClearAttachments(cb, 1, &attachment, 1, &row);
    }
    p_vkCmdEndRenderPass(cb);
    end_oneshot(cb);
    s_test_vram_shader = 0;
    const int drawn = vk_renderer_present_vram(0, 240, 320, 1, 1, 1);
    return vk_renderer_set_internal_scale_live(previous) == previous && drawn && s_test_vram_shader;
}

int vk_renderer_test_camera_bands(void) {
    const PsxShownPicture plan[] = {{.frame = 0, .alpha = 1}, {.frame = 1, .kind = 1, .alpha = .5f}};
    if (!vk_renderer_configure_interpolation(1, 120, 120, 2) || !vk_renderer_shown_script(plan, 2, 1000, 100))
        return 0;
    vkb_set_draw_area(0, 0, 319, 239);
    request_camera_mode(PSX_CAMERA_LEGACY);
    vkb_wide_clear(0, 0, 240, 0);
    const int index = existing_wide(0);
    if (index < 0) return 0;
    vkb_draw_flat_rect(24, 24, 8, 8, 0x001f);
    flush_geometry();
    if (!s_building[index][0].nc) return 0;
    request_camera_mode(PSX_CAMERA_PERSPECTIVE);
    if (s_building[index][0].active || s_building[index][0].nc) {
        fprintf(stderr, "A real change of camera mode retained the old history\n");
        return 0;
    }
    vkb_set_presentation_yaw(0, 256, 140, 150, 128, 128);
    vkb_wide_clear(0, 240, 240, 0);
    if (!s_building[index][1].active || s_view_mode != PSX_CAMERA_LEGACY) {
        fprintf(stderr, "Restoring the first camera band discarded the second recording\n");
        return 0;
    }
    vkb_set_draw_area(0, 240, 319, 479);
    vkb_set_draw_offset(0, 240);
    gpu_sync();
    VkRecordedScene *scene = &s_building[index][1];
    for (int i = 0; i < 3; ++i)
        s_vmap[i] = (Vert){.visual_x = i == 1 ? 80.f : 36.f, .visual_y = i == 2 ? 315.f : 292.f,
                           .visual_z = .75f, .visual_w = 1.f, .r = 1.f};
    between_batch(VK_NULL_HANDLE, index, 0, 0, 3, wide_dx() + 5, -1, 0, 0, 0, NULL);
    if (scene->nc != 1 || scene->nt != 1 || !scene->world) return 0;
    VkHistoryCommand original;
    VkHistoryVertex recorded[3];
    memcpy(&original, scene->commands.data, sizeof original);
    memcpy(recorded, scene->vertices.data, sizeof recorded);
    vkb_set_draw_area(0, 0, 319, 239);
    if (s_view_mode != PSX_CAMERA_LEGACY || !scene->active || scene->nc != 1 || scene->nt != 1 ||
        !scene->commands.data || !scene->vertices.data || memcmp(&original, scene->commands.data, sizeof original) ||
        memcmp(recorded, scene->vertices.data, sizeof recorded)) return 0;
    vkb_set_draw_area(0, 240, 319, 479);
    if (s_view_mode != PSX_CAMERA_PERSPECTIVE || !scene->active || scene->nc != 1 || scene->nt != 1 ||
        !scene->commands.data || !scene->vertices.data || memcmp(&original, scene->commands.data, sizeof original) ||
        memcmp(recorded, scene->vertices.data, sizeof recorded)) return 0;
    s_last_scene.view = s_now_scene.view = scene->view;
    s_last_scene.camera = s_now_scene.camera = scene->camera;
    s_last_scene.view.center_x = 148.f;
    const GpuTemporalBuffer saved = s_from_buf;
    s_from_buf = scene->triangles;
    int ok = 1;
    for (int mode = 0; mode < 3; ++mode) {
        const float alpha = mode == 0 ? 1.f : .5f;
        if (mode == 2) s_last_scene.camera.mode = PSX_CAMERA_LEGACY;
        const PsxViewRotation view = replay_phase_view(alpha);
        const float expected_center = mode == 1 ? 164.f : 180.f;
        Vert replay[3] = {0};
        VkReplayBuffer buffer = {.map = replay, .room = sizeof replay};
        size_t written = 0;
        s_prepared_current.cutoff = UINT64_MAX;
        s_prepared_current.count = s_projection_prepare_failed = 0;
        replay_layer(VK_NULL_HANDLE, &buffer, &written, scene, alpha, &view, CURRENT_SCENE, 0, 1, 0);
        const VkPreparedDraw *queued = &s_prepared_current.draw[0];
        if (s_projection_prepare_failed || s_prepared_current.count != 1 || queued->command != scene->commands.data ||
            queued->range.count != 3 || !queued->range.vertices) {
            fprintf(stderr, "Camera case %d did not queue the triangle\n", mode);
            ok = 0;
            break;
        }
        const Vert *corners = queued->range.vertices;
        for (int i = 0; i < 3; ++i) {
            const Vert *corner = &corners[i];
            const float expected_y = i == 2 ? 75.f : 52.f;
            const float weight = scene->view.pitch_cos + scene->view.pitch_sin * (expected_y - 120.f) / 128.f;
            const float expected_x = (i == 1 ? 125.f : 81.f) + (expected_center - 180.f) * (1.f - weight);
            if (!(written == sizeof replay && view.center_x == expected_center && corner->visual_w > 0.f &&
                  fabsf(corner->visual_x / corner->visual_w - expected_x) < .001f &&
                  fabsf(corner->visual_y / corner->visual_w - expected_y) < .001f)) {
                fprintf(stderr, "Camera case %d: centre %f, corner %d: %f %f / %f\n",
                        mode, view.center_x, i, corner->visual_x, corner->visual_y, corner->visual_w);
                ok = 0;
            }
        }
    }
    s_prepared_current.count = 0;
    s_from_buf = saved;
    vk_renderer_configure_interpolation(0, 120, 120, 2);
    return ok;
}
