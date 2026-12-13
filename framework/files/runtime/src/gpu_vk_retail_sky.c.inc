/* The cell map and extension outlive a draw. Replacing either invalidates recorded sky primitives. */
#ifdef PSX_HAS_GAME_HOST
#include "game_host.h"
#if __has_include(<webp/decode.h>)
#include <webp/decode.h>
#else
#include <src/webp/decode.h>
#endif
#endif
static struct {
    int rows, columns, tall, irregular, period, focal, ext_width, ext_rows, band, smooth, rgba, gpu_dirty;
    float scale;
    int32_t cells[96][2];
    uint8_t *indices;
    VkBuffer table;
    VkDeviceMemory table_mem;
    void *table_map;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorPool pool;
    VkDescriptorSet set;
} s_retail;
static void retail_drop_image(void) {
    if (s_retail.view)
        p_vkDestroyImageView(s_dev, s_retail.view, NULL);
    if (s_retail.image)
        p_vkDestroyImage(s_dev, s_retail.image, NULL);
    if (s_retail.memory)
        p_vkFreeMemory(s_dev, s_retail.memory, NULL);
    s_retail.view = VK_NULL_HANDLE;
    s_retail.image = VK_NULL_HANDLE;
    s_retail.memory = VK_NULL_HANDLE;
}
static void retail_shutdown(void) {
    if (s_retail.pool)
        p_vkDestroyDescriptorPool(s_dev, s_retail.pool, NULL);
    if (s_retail.table_map)
        p_vkUnmapMemory(s_dev, s_retail.table_mem);
    if (s_retail.table)
        p_vkDestroyBuffer(s_dev, s_retail.table, NULL);
    if (s_retail.table_mem)
        p_vkFreeMemory(s_dev, s_retail.table_mem, NULL);
    retail_drop_image();
    free(s_retail.indices);
    memset(&s_retail, 0, sizeof s_retail);
}
static void retail_changed(void) {
    if (s_ready)
        flush_tex_batch();
    between_invalidate();
    s_retail.gpu_dirty = 1;
}
static void vkb_set_sky_cells(int rows, int columns, int tall, int period, int focal, const int32_t *cells,
                              int irregular) {
    if (rows <= 0 || columns <= 0 || rows > 96 / columns || tall < 1 || tall > 256 || period <= 0 || focal <= 0 ||
        !cells)
        rows = columns = tall = period = focal = 0;
    const size_t bytes = (size_t)rows * columns * 2 * sizeof(int32_t);
    if (s_retail.rows == rows && s_retail.columns == columns && s_retail.tall == tall && s_retail.period == period &&
        s_retail.focal == focal && s_retail.irregular == irregular && (!bytes || !memcmp(s_retail.cells, cells, bytes)))
        return;
    retail_changed();
    s_retail.rows = rows;
    s_retail.columns = columns;
    s_retail.tall = tall;
    s_retail.focal = focal;
    s_retail.period = period;
    s_retail.irregular = irregular;
    if (bytes)
        memcpy(s_retail.cells, cells, bytes);
}
static void vkb_set_sky_extension(int width, int rows, int band, const uint8_t *indices) {
    if (!indices || width < 1 || width > 4096 || rows < 1 || rows > 512 || band < 0 || band >= rows)
        width = rows = band = 0;
    const size_t bytes = (size_t)width * rows;
    if (s_retail.ext_width == width && s_retail.ext_rows == rows && s_retail.band == band &&
        (!bytes || !memcmp(s_retail.indices, indices, bytes)))
        return;
    uint8_t *next = bytes ? malloc(bytes) : NULL;
    if (bytes && !next)
        return;
    if (bytes)
        memcpy(next, indices, bytes);
    retail_changed();
    free(s_retail.indices);
    s_retail.indices = next;
    s_retail.ext_width = width;
    s_retail.ext_rows = rows;
    s_retail.band = band;
}
static void vkb_set_sky_look(int size, int smooth) {
    float scale = size > 0 ? size * .001f : 1.f;
    if (s_retail.scale == scale && s_retail.smooth == smooth)
        return;
    retail_changed();
    s_retail.scale = scale;
    s_retail.smooth = smooth;
}
static int retail_upload_image(void) {
    int w = SDL_max(1, s_retail.ext_width), h = SDL_max(1, s_retail.ext_rows), channels = 1;
    const uint8_t zero = 0;
    const uint8_t *pixels = s_retail.indices ? s_retail.indices : &zero;
#ifdef PSX_HAS_GAME_HOST
    int layout_kind = 0;
    uint8_t *decoded = NULL;
    if (s_retail.indices) {
        size_t bytes = 0;
        int layout = 0;
        const uint8_t *encoded = psx_game_sky_overlay(w, h, s_retail.band, s_retail.indices, &bytes, &layout);
        int dw, dh;
        VkPhysicalDeviceProperties props;
        p_vkGetPhysicalDeviceProperties(s_phys, &props);
        if (encoded && WebPGetInfo(encoded, bytes, &dw, &dh) && dw > 0 && dh > 0 &&
            ((layout == PSX_SKY_ATLAS_RGBA_UPPER && (int64_t)dw*h == (int64_t)dh*w) ||
             (layout == PSX_SKY_ATLAS_JUPITER_TOWERS && dw == PSX_JUPITER_ATLAS_WIDTH && dh == PSX_JUPITER_ATLAS_HEIGHT)) && (uint32_t)dw <= props.limits.maxImageDimension2D &&
            (uint32_t)dh <= props.limits.maxImageDimension2D)
            decoded = WebPDecodeRGBA(encoded, bytes, &dw, &dh);
        if (decoded && layout == PSX_SKY_ATLAS_JUPITER_TOWERS &&
            !psx_jupiter_tower_atlas_valid(decoded,(size_t)dw*dh*4,dw*4,dw,dh,s_retail.indices,w,h,s_retail.band)) {
            WebPFree(decoded);
            decoded = NULL;
        }
        if (decoded) {
            layout_kind = layout;
            pixels = decoded;
            channels = 4;
            w = dw;
            h = dh;
        }
    }
#endif
    VkDeviceSize bytes = (VkDeviceSize)w * h * channels;
    VkBuffer staging;
    VkDeviceMemory memory;
    void *map;
    const int staged = make_staging(bytes, &staging, &memory, &map);
    if (staged)
        memcpy(map, pixels, (size_t)bytes);
#ifdef PSX_HAS_GAME_HOST
    if (decoded)
        WebPFree(decoded);
#endif
    if (!staged)
        return 0;
    if (!make_image(channels == 4 ? VK_FORMAT_R8G8B8A8_UINT : VK_FORMAT_R8_UINT, w, h,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                    &s_retail.image, &s_retail.memory, &s_retail.view)) {
        free_staging(staging, memory);
        return 0;
    }
    VkCommandBuffer cb = begin_oneshot();
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    img_to(cb, s_retail.image, &layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = (VkExtent3D){w, h, 1};
    p_vkCmdCopyBufferToImage(cb, staging, s_retail.image, layout, 1, &copy);
    img_to(cb, s_retail.image, &layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    defer_staging(staging, memory);
    end_oneshot(cb);
    s_retail.rgba = 0;
#ifdef PSX_HAS_GAME_HOST
    if (channels == 4) s_retail.rgba = layout_kind;
#endif
    return 1;
}
static int retail_prepare(void) {
    if (s_retail.set && s_retail.view && !s_retail.gpu_dirty)
        return 1;
    if (s_retail.view) {
        gpu_sync();
        present_retire(1);
        vk_require(p_vkQueueWaitIdle(s_queue), "retail sky replacement");
        retail_drop_image();
    }
    if (!s_retail.table && !create_mapped_buffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 96 * 16, &s_retail.table,
                                                 &s_retail.table_mem, &s_retail.table_map))
        return 0;
    if (!s_retail.pool) {
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
        VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 1;
        pool.poolSizeCount = 2;
        pool.pPoolSizes = sizes;
        if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_retail.pool) != VK_SUCCESS)
            return 0;
    }
    if (!s_retail.set) {
        VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = s_retail.pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &s_dsl_retail;
        if (p_vkAllocateDescriptorSets(s_dev, &alloc, &s_retail.set) != VK_SUCCESS)
            return 0;
    }
    for (int i = 0; i < s_retail.rows * s_retail.columns; ++i)
        memcpy((uint8_t *)s_retail.table_map + 16 * i, s_retail.cells[i], 8);
    if (!retail_upload_image())
        return 0;
    VkDescriptorBufferInfo table = {s_retail.table, 0, 96 * 16};
    VkDescriptorImageInfo image = {s_samp, s_retail.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet writes[] = {{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                      .dstSet = s_retail.set,
                                      .dstBinding = 0,
                                      .descriptorCount = 1,
                                      .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                      .pBufferInfo = &table},
                                     {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                      .dstSet = s_retail.set,
                                      .dstBinding = 1,
                                      .descriptorCount = 1,
                                      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &image}};
    p_vkUpdateDescriptorSets(s_dev, 2, writes, 0, NULL);
    s_retail.gpu_dirty = 0;
    return 1;
}
static int retail_mode(void) {
    static int mode = -2;
    if (mode == -2) {
        const char *env = getenv("PSX_SKY_MAP");
        mode = env ? atoi(env) : -1;
    }
    return mode;
}
static int retail_cell(int page_x, int page_y, int depth, const int *limits, float y) {
    if (depth != 1 || !s_sky_column || !s_retail.rows || !s_geometry_corrected)
        return -1;
    const float focal_scale = s_view.center_x > 0 ? s_view.focal_y / s_view.center_x : 1;
    if (retail_mode() == 0 && focal_scale == 1)
        return -1;
    if (s_retail.irregular && !s_view.active && !s_retail.ext_rows && s_retail.smooth != 2 && focal_scale == 1)
        return -1;
    const int wanted = (int)(fabsf(s_sky_column) + .5f) - 1;
    const int x = page_x + (limits[0] >> 1), v = page_y + limits[1], n = s_retail.rows * s_retail.columns;
    float nearest = 1e9f;
    int result = -1;
    for (int pass = 0; pass < 2 && result < 0; ++pass)
        for (int j = 0; j < n; ++j) {
            if (!pass ? j % s_retail.columns != wanted : s_retail.irregular)
                continue;
            const int *cell = s_retail.cells[j];
            if (x < cell[0] || x >= cell[0] + 32 || v < cell[1] || v >= cell[1] + s_retail.tall)
                continue;
            float delta = fabsf((j / s_retail.columns) * s_retail.tall + v - cell[1] - (y - s_off_y));
            if (delta < nearest) {
                nearest = delta;
                result = j;
            }
        }
    return result;
}
static void retail_push(TexPush *p) {
    p->shape[0] = s_retail.rows;
    p->shape[1] = s_retail.columns;
    p->shape[2] = s_retail.tall;
    p->shape[3] = s_retail.rgba;
    p->grown[0] = s_retail.ext_rows;
    p->grown[1] = s_retail.band;
    p->grown[2] = retail_mode() < 0 ? s_retail.smooth : 0;
    p->sky[0] = (float)(retail_mode() < 0 ? 1 : retail_mode());
    p->sky[1] = (float)(s_retail.period / 6.283185307179586);
    p->sky[2] = retail_mode() < 0 && s_retail.scale > 0.f ? s_retail.scale : 1.f;
    p->sky[3] = (float)s_retail.focal;
    p->frame[0] = s_view.center_x > 0 ? s_view.focal_y / s_view.center_x : 1;
    p->frame[1] = s_view.focal_y;
    p->frame[2] = s_view.focal_x;
    p->frame[3] = s_view.horizon - 120.f;
}

static void retail_bind(VkCommandBuffer cb,TexPush *push,int surface,int top) {
    retail_push(push);
    p_vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,s_pl_tex,1,1,&s_retail.set,0,NULL);
#ifdef PSX_HAS_GAME_HOST
    if (weather_bind(cb,s_pl_tex,2,surface,top)) {
        push->fade[3] = 0;
        return;
    }
#else
    (void)surface;
    (void)top;
#endif
    /* Sky tiles use the distance fade slot for their inverse projection without an atmosphere buffer. */
    const PsxCameraProjection lens = vk_view_lens();
    push->fade[0] = s_view.pitch_sin;
    push->fade[1] = s_view.pitch_cos;
    push->fade[2] = (float)lens.compression;
    push->fade[3] = s_view.focal_x > 0 ? (float)lens.focal_x / s_view.focal_x : 1.f;
}
