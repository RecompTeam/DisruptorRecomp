#include "game/render/sky_panorama_source.inc"

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;
} VkPanorama;

static VkPanorama s_panoramas[3];
static VkDescriptorPool s_sky_pool;
static VkPipelineLayout s_sky_layout;
static VkShaderModule s_sky_vert, s_sky_frag, s_plain_frag;
static VkPipeline s_sky_pipe, s_sky_ms_pipe;
static VkSampleCountFlagBits s_sky_samples;
static VkSampler s_sky_sampler;
static int s_night_area;
static float s_night_ceiling;

enum { SKY_SMOKE, SKY_WINDOW, SKY_SOLID, SKY_EDGE, SKY_PLAIN_WINDOW, SKY_PLAIN, SKY_PASS_COUNT };
static VkPipeline s_detail_pipe[SKY_PASS_COUNT][5];
static VkShaderModule s_detail_vs[3], s_detail_fs[2];
static VkBuffer s_fog_buffer;
static VkDeviceMemory s_fog_memory;
static unsigned s_fog_count, s_fog_solids;

static void sky_details_free(void) {
    for (int p = 0; p < SKY_PASS_COUNT; ++p)
        for (int n = 0; n < 5; ++n) {
            if (s_detail_pipe[p][n])
                p_vkDestroyPipeline(s_dev, s_detail_pipe[p][n], NULL);
            s_detail_pipe[p][n] = VK_NULL_HANDLE;
        }
    for (int i = 0; i < 3; ++i) {
        if (s_detail_vs[i])
            p_vkDestroyShaderModule(s_dev, s_detail_vs[i], NULL);
        s_detail_vs[i] = VK_NULL_HANDLE;
    }
    for (int i = 0; i < 2; ++i) {
        if (s_detail_fs[i])
            p_vkDestroyShaderModule(s_dev, s_detail_fs[i], NULL);
        s_detail_fs[i] = VK_NULL_HANDLE;
    }
    if (s_fog_memory)
        p_vkUnmapMemory(s_dev, s_fog_memory);
    if (s_fog_buffer)
        p_vkDestroyBuffer(s_dev, s_fog_buffer, NULL);
    if (s_fog_memory)
        p_vkFreeMemory(s_dev, s_fog_memory, NULL);
    s_fog_buffer = VK_NULL_HANDLE;
    s_fog_memory = VK_NULL_HANDLE;
    s_fog_count = s_fog_solids = 0;
}
static int sky_upload_mesh(const PsxNightVertex *vertices, int count) {
    if (!vertices || count <= 0)
        return 0;
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *map;
    if (!create_mapped_buffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (VkDeviceSize)count * sizeof(*vertices), &buffer,
                              &memory, &map))
        return 0;
    memcpy(map, vertices, (size_t)count * sizeof(*vertices));
    if (s_fog_buffer)
        defer_staging(s_fog_buffer, s_fog_memory);
    s_fog_buffer = buffer;
    s_fog_memory = memory;
    s_fog_count = s_fog_solids = (unsigned)count;
    while (s_fog_solids && vertices[s_fog_solids - 1].page == 0xffffu)
        --s_fog_solids;
    return 1;
}
static VkPipeline sky_detail_pipeline(int kind) {
    VkSampleCountFlagBits samples = s_ms_drawing ? s_ms_count : VK_SAMPLE_COUNT_1_BIT;
    int slot = 0;
    for (unsigned n = samples; n > 1; n >>= 1)
        ++slot;
    if (slot >= 5)
        return VK_NULL_HANDLE;
    VkPipeline *pipeline = &s_detail_pipe[kind][slot];
    if (*pipeline)
        return *pipeline;
    if (kind == SKY_PLAIN || kind == SKY_PLAIN_WINDOW) {
        if (!s_plain_frag) s_plain_frag = make_module(spv_sky_plain_frag,spv_sky_plain_frag_size);
        if (!s_plain_frag) return VK_NULL_HANDLE;
        if (kind == SKY_PLAIN) {
            *pipeline = screen_pipeline(s_sky_vert,s_plain_frag,s_sky_layout,s_ms_drawing ? s_ms_pass : s_rpass,samples,NULL);
            return *pipeline;
        }
    }
    const int window = kind == SKY_WINDOW || kind == SKY_PLAIN_WINDOW;
    const int mesh = kind == SKY_SOLID || kind == SKY_EDGE;
    const int vertex = mesh ? 2 : window ? 1 : 0;
    if (!s_detail_vs[vertex]) {
        const uint32_t *words = mesh                 ? spv_triton_fog_vert
                                : window ? spv_triton_window_vert
                                                     : spv_factory_smoke_vert;
        uint32_t bytes = mesh                 ? spv_triton_fog_vert_size
                         : window ? spv_triton_window_vert_size
                                              : spv_factory_smoke_vert_size;
        s_detail_vs[vertex] = make_module(words, bytes);
    }
    const int fragment = mesh ? 1 : 0;
    if (!window && !s_detail_fs[fragment])
        s_detail_fs[fragment] = mesh ? make_module(spv_triton_fog_frag, spv_triton_fog_frag_size)
                                     : make_module(spv_factory_smoke_frag, spv_factory_smoke_frag_size);
    VkShaderModule fs = kind == SKY_PLAIN_WINDOW ? s_plain_frag : window ? s_sky_frag : s_detail_fs[fragment];
    if (!s_detail_vs[vertex] || !fs)
        return VK_NULL_HANDLE;
    VkVertexInputBindingDescription binding = {0, sizeof(PsxNightVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(PsxNightVertex, position)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(PsxNightVertex, uv)},
        {2, 0, VK_FORMAT_R16G16_UINT, offsetof(PsxNightVertex, clut)}};
    VkPipelineVertexInputStateCreateInfo inputs = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    inputs.vertexBindingDescriptionCount = 1;
    inputs.pVertexBindingDescriptions = &binding;
    inputs.vertexAttributeDescriptionCount = 3;
    inputs.pVertexAttributeDescriptions = attributes;
    VkPipelineColorBlendAttachmentState blend = {0};
    blend.colorWriteMask = 0xf;
    if (kind != SKY_SOLID) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }
    *pipeline = screen_pipeline_state(s_detail_vs[vertex], fs, s_sky_layout, s_ms_drawing ? s_ms_pass : s_rpass,
                                      samples, NULL, 1, &blend, mesh ? &inputs : NULL);
    return *pipeline;
}
static void sky_detail_draw(VkCommandBuffer cb, int kind, const VkSkyParams *push, VkDescriptorSet texture,
                            uint32_t first, uint32_t count) {
    if (!count || !texture)
        return;
    VkPipeline pipe = sky_detail_pipeline(kind);
    if (!pipe)
        return;
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_sky_layout, 0, 1, &texture, 0, NULL);
    p_vkCmdPushConstants(cb, s_sky_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *push,
                         push);
    if (kind == SKY_SOLID || kind == SKY_EDGE) {
        VkDeviceSize offset = 0;
        p_vkCmdBindVertexBuffers(cb, 0, 1, &s_fog_buffer, &offset);
    }
    p_vkCmdDraw(cb, count, 1, first, 0);
}

static void vk_sky_destroy(void) {
    sky_details_free();
    if (s_sky_pool)
        p_vkDestroyDescriptorPool(s_dev, s_sky_pool, NULL);
    for (unsigned i = 0; i < 3; ++i) {
        VkPanorama *p = &s_panoramas[i];
        if (p->view)
            p_vkDestroyImageView(s_dev, p->view, NULL);
        if (p->image)
            p_vkDestroyImage(s_dev, p->image, NULL);
        if (p->memory)
            p_vkFreeMemory(s_dev, p->memory, NULL);
        *p = (VkPanorama){0};
    }
    if (s_sky_pipe)
        p_vkDestroyPipeline(s_dev, s_sky_pipe, NULL);
    if (s_sky_ms_pipe)
        p_vkDestroyPipeline(s_dev, s_sky_ms_pipe, NULL);
    s_sky_ms_pipe = VK_NULL_HANDLE;
    s_sky_samples = VK_SAMPLE_COUNT_1_BIT;
    if (s_sky_layout)
        p_vkDestroyPipelineLayout(s_dev, s_sky_layout, NULL);
    if (s_sky_vert)
        p_vkDestroyShaderModule(s_dev, s_sky_vert, NULL);
    if (s_plain_frag) p_vkDestroyShaderModule(s_dev,s_plain_frag,NULL);
    s_plain_frag = VK_NULL_HANDLE;
    if (s_sky_frag)
        p_vkDestroyShaderModule(s_dev, s_sky_frag, NULL);
    if (s_sky_sampler)
        p_vkDestroySampler(s_dev, s_sky_sampler, NULL);
    s_sky_pool = VK_NULL_HANDLE;
    s_sky_pipe = VK_NULL_HANDLE;
    s_sky_layout = VK_NULL_HANDLE;
    s_sky_vert = s_sky_frag = VK_NULL_HANDLE;
    s_sky_sampler = VK_NULL_HANDLE;
    s_night_area = 0;
}

static int vk_sky_prepare(void) {
    if (s_sky_pipe)
        return 1;
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3}};
    VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 3;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &s_sky_pool) != VK_SUCCESS)
        goto fail;
    VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (p_vkCreateSampler(s_dev, &sampler, NULL, &s_sky_sampler) != VK_SUCCESS)
        goto fail;
    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(VkSkyParams)};
    VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    const VkDescriptorSetLayout layouts[] = {s_dsl_tex, s_weather_layout};
    layout.setLayoutCount = 2;
    layout.pSetLayouts = layouts;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &s_sky_layout) != VK_SUCCESS)
        goto fail;
    s_sky_vert = make_module(spv_present_vert, spv_present_vert_size);
    s_sky_frag = make_module(spv_sky_panorama_frag, spv_sky_panorama_frag_size);
    if (!s_sky_vert || !s_sky_frag)
        goto fail;
    s_sky_pipe = screen_pipeline(s_sky_vert, s_sky_frag, s_sky_layout, s_rpass, VK_SAMPLE_COUNT_1_BIT, NULL);
    if (s_sky_pipe)
        return 1;
fail:
    vk_sky_destroy();
    return vk_die("panorama pipeline unavailable");
}

static VkDescriptorSet vk_sky_texture(NightSky kind) {
    VkPanorama *p = &s_panoramas[kind];
    if (p->set)
        return p->set;
    SDL_Surface *rgb = night_pixels(kind);
    if (!rgb)
        return VK_NULL_HANDLE;
    const int width = rgb->w, height = rgb->h;
    VkBuffer staging;
    VkDeviceMemory memory;
    void *mapped;
    if (!make_staging((VkDeviceSize)width * height * 4, &staging, &memory, &mapped)) {
        night_free_pixels(rgb);
        return VK_NULL_HANDLE;
    }
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = (const uint8_t *)rgb->pixels + (size_t)y * rgb->pitch;
        uint8_t *dst = (uint8_t *)mapped + (size_t)y * width * 4;
        for (int x = 0; x < width; ++x) {
            memcpy(dst + 4 * x, src + 3 * x, 3);
            dst[4 * x + 3] = 255;
        }
    }
    night_free_pixels(rgb);
    if (!make_image(VK_FORMAT_R8G8B8A8_UNORM, width, height,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &p->image,
                    &p->memory, &p->view)) {
        free_staging(staging, memory);
        return VK_NULL_HANDLE;
    }
    VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = s_sky_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &s_dsl_tex;
    VkDescriptorSet set;
    if (p_vkAllocateDescriptorSets(s_dev, &alloc, &set) != VK_SUCCESS) {
        p_vkDestroyImageView(s_dev, p->view, NULL);
        p_vkDestroyImage(s_dev, p->image, NULL);
        p_vkFreeMemory(s_dev, p->memory, NULL);
        *p = (VkPanorama){0};
        free_staging(staging, memory);
        return VK_NULL_HANDLE;
    }
    bind_surface_data(set);
    VkCommandBuffer cb = begin_oneshot();
    VkImageLayout state = VK_IMAGE_LAYOUT_UNDEFINED;
    img_to(cb, p->image, &state, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = (VkExtent3D){(uint32_t)width, (uint32_t)height, 1};
    p_vkCmdCopyBufferToImage(cb, staging, p->image, state, 1, &copy);
    img_to(cb, p->image, &state, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    end_oneshot(cb);
    defer_staging(staging, memory);
    VkDescriptorImageInfo image = {s_sky_sampler, p->view, state};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    p_vkUpdateDescriptorSets(s_dev, 1, &write, 0, NULL);
    return p->set = set;
}

static VkDescriptorSet sky_for_clear(int y, int h, uint16_t color, VkSkyParams *push) {
    if (h != 240)
        return VK_NULL_HANDLE;
    int32_t eye[4] = {0};
    int view, balcony = 0;
    int64_t smoke_tick = -1;
    NightSky kind;
    if (color == 0x1a76) {
        kind = SKY_CHEMICAL;
        view = psx_game_chemical_sky_view(y, eye, &smoke_tick);
    } else if (color == 0x49ef) {
        kind = SKY_ROOFTOPS;
        view = psx_game_rooftops_sky_view(y, eye);
    } else if (color == 0x18a4) {
        kind = NIGHT_TERRAIN;
        view = psx_game_night_sky_view(y, eye, &balcony);
    } else
        return VK_NULL_HANDLE;
    if (view < 0 || !vk_sky_prepare())
        return VK_NULL_HANDLE;
    if (kind == NIGHT_TERRAIN) {
        if (!eye[3]) {
            int count = 0;
            (void)psx_game_night_geometry(0, &count);
            return VK_NULL_HANDLE;
        }
        if (!(s_sky_fog_end > s_sky_fog_start))
            return VK_NULL_HANDLE;
        if (s_night_area != eye[3]) {
            int count = 0;
            const PsxNightVertex *mesh = psx_game_night_geometry(eye[3], &count);
            if (!sky_upload_mesh(mesh, count))
                return VK_NULL_HANDLE;
            s_night_ceiling = mesh[0].position[1];
            for (int i = 1; i < count; ++i)
                s_night_ceiling = fmaxf(s_night_ceiling, mesh[i].position[1]);
            s_night_area = eye[3];
        }
    }
    const float fy = s_view.focal_y > 1.0f ? s_view.focal_y : 160.0f;
    const float fx = s_view.focal_x > 1.0f ? s_view.focal_x : fy;
    const float yaw = atan2f(s_view.yaw_sin, s_view.yaw_cos) / 6.28318530718f;
    const float open = (view >> 24) / 127.0f;
    *push = (VkSkyParams){
        {(float)s_wide_w * .5f, (float)y, 1.0f / s_scale, fx},
        {fy, s_view.pitch_sin, s_view.pitch_cos != 0.0f ? s_view.pitch_cos : 1.0f, -(view & 255) / 256.0f - yaw},
        {(color & 31) / 31.0f, ((color >> 5) & 31) / 31.0f, ((color >> 10) & 31) / 31.0f,
         kind == SKY_CHEMICAL   ? 3.0f
         : kind == SKY_ROOFTOPS ? 1.0f
                                : 0.0f},
        {kind == SKY_CHEMICAL ? (float)(-eye[3] - 1) : 0.0f, kind == SKY_ROOFTOPS ? .25f : 0.0f, 0.0f,
         balcony ? 0.0f : open},
        {s_sky_fog_start, s_sky_fog_end, s_night_ceiling - eye[1], balcony ? open : 0.0f}};
    for (int k = 0; k < 3; ++k)
        push->eye[k] = (float)eye[k];
    push->tick = kind == SKY_CHEMICAL && smoke_tick >= 0 ? (int32_t)smoke_tick : -1;
    push->eye[3] =
        push->tick >= 0 ? (float)((uint32_t)smoke_tick % PSX_FACTORY_SMOKE_CYCLE) / PSX_FACTORY_SMOKE_CYCLE : 0.f;
    push->area = eye[3];
    push->basin = ((view >> 16) & 255) / 255.f;
    const PsxCameraProjection lens=vk_view_lens();
    push->projected[0]=(float)lens.focal_x;
    push->projected[1]=(float)lens.focal_y;
    push->projected[2]=(float)lens.compression;
    return vk_sky_texture(kind);
}

static void sky_draw(VkCommandBuffer cb, int surface, VkDescriptorSet texture, const VkSkyParams *push, VkRect2D region,
                     VkDescriptorSet raw) {
    const int weather = weather_bind(cb,s_sky_layout,1,surface,(int)push->frame[1]);
    VkViewport viewport = {
        (float)region.offset.x, (float)region.offset.y, (float)region.extent.width, (float)region.extent.height, 0, 1};
    p_vkCmdSetViewport(cb, 0, 1, &viewport);
    p_vkCmdSetScissor(cb, 0, 1, &region);
    if (weather && s_ms_drawing && (!s_sky_ms_pipe || s_sky_samples != s_ms_count)) {
        if (s_sky_ms_pipe)
            p_vkDestroyPipeline(s_dev, s_sky_ms_pipe, NULL);
        s_sky_ms_pipe = screen_pipeline(s_sky_vert, s_sky_frag, s_sky_layout, s_ms_pass, s_ms_count, NULL);
        s_sky_samples = s_ms_count;
        if (!s_sky_ms_pipe)
            return;
    }
    const VkPipeline pipeline = weather ? (s_ms_drawing ? s_sky_ms_pipe : s_sky_pipe) : sky_detail_pipeline(SKY_PLAIN);
    if (!pipeline) return;
    p_vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_sky_layout, 0, 1, &texture, 0, NULL);
    p_vkCmdPushConstants(cb, s_sky_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *push,
                         push);
    p_vkCmdDraw(cb, 3, 1, 0, 0);
    if (push->fog[3] == 3.f && push->tick >= 0) {
        sky_detail_draw(cb, SKY_SMOKE, push, texture, 0, 3 * 16 * 6);
    } else if (push->fog[3] == 0.f && push->area == s_night_area && s_fog_count) {
        if (push->range[3] > 0) {
            VkSkyParams window = *push;
            window.window = 1;
            window.style[3] = 0;
            sky_detail_draw(cb, weather ? SKY_WINDOW : SKY_PLAIN_WINDOW, &window, texture, 0, 30);
        }
        const float horizon = 120.f + push->camera[0] * push->camera[1] / fmaxf(push->camera[2], .001f);
        if (push->range[3] > 0 || push->style[3] > 0 ||
            horizon * push->range[1] > fmaxf(push->range[2], 1.f) * push->camera[0]) {
            sky_detail_draw(cb, SKY_SOLID, push, raw, 0, s_fog_solids);
            sky_detail_draw(cb, SKY_EDGE, push, raw, s_fog_solids, s_fog_count - s_fog_solids);
        }
    }
}
