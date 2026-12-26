/* A bracket owns the exact texture versions and ordered display vertices used by its two real frames. */
enum { VK_HISTORY_TEXTURES = 128, VK_HISTORY_COMMANDS = 2048 };
typedef union {
    TexVert tex;
    Vert geo;
} VkHistoryVertex;
typedef struct {
    int first, count, textured, texture, retail, held, sorted, gap, grown, semi, mask, check, filter, twin[4], top, end,
        left, right, nearest, palette, group_end;
    float pitch_offset;
} VkHistoryCommand;
typedef struct {
    int active, bad, width, height, top, base_x, world, nc, nt, first_world_command;
    int world_end, has_effects;
    int uv_center_status;
    float uv_center_x;
    uint16_t clear;
    uint32_t material_tick;
    int64_t water_tick, effect_tick;
    float flash[2];
    uint64_t refs[2];
    VkDescriptorSet panorama;
    int sky_texture;
    VkSkyParams sky;
    PsxCameraPresentBand camera;
    PsxViewRotation view;
#ifdef PSX_HAS_GAME_HOST
    VkAtmosphere atmosphere;
#endif
    GpuTemporalBuffer commands, vertices, triangles;
    GpuTemporalCachedIndex index;
} VkRecordedScene;
typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkImageLayout layout;
    VkDescriptorSet set;
    uint64_t revision, stamp[HISTORY_ROWS][HISTORY_COLS];
    VkTileMask locked, ready;
    unsigned users;
} VkRecordedTexture;
typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *map;
    size_t room;
} VkReplayBuffer;

/* Reuse the already projected prior vertices for the depth-only fill. */
typedef struct {
    VkBuffer buffer;
    VkDeviceSize offset;
    VkRect2D clip;
    uint32_t count;
    VkDescriptorSet texture;
    union { TexPush textured; GeoPush flat; } push;
    unsigned covered_first, covered_count;
} VkPriorDepthDraw;
typedef struct { uint32_t first, count; } VkPriorSpan;
static VkPriorDepthDraw s_prior_depth[VK_HISTORY_COMMANDS];
static VkPriorSpan s_prior_covered[GPU_TEMPORAL_MAX_TRIANGLES];
static unsigned char s_prior_coverable[GPU_TEMPORAL_MAX_TRIANGLES];
static unsigned s_prior_depth_count, s_prior_covered_count;
static VkPipeline s_mark_uncovered[VK_SAMPLE_COUNT_8_BIT + 1];

static VkRecordedScene s_building[VK_WIDE_GAME_SURF][2], s_last_scene, s_now_scene;
static VkRecordedTexture s_recorded_textures[VK_HISTORY_TEXTURES];
static VkDescriptorPool s_recorded_pool;
static int s_recent_texture = -1;
static VkReplayBuffer s_replay_buffers[VK_FRAMES];
static GpuTemporalMeshWorkspace s_motion_workspace;
static GpuTemporalBuffer s_from_buf, s_matches_buf, s_old_from_buf, s_old_to_buf, s_gone_buf;
static GpuTemporalCamera s_motion_camera;
static GpuTemporalMeshStats s_motion_stats;
static uint64_t s_bracket, s_last_drawn_bracket, s_match_bracket;
static uint64_t s_extra_cost, s_costly_until, s_cost_sample, s_last_native_deadline;
static int s_pair_moving;

static PsxShownScript s_vk_script;
void vk_renderer_shown_log_begin(uint64_t first, uint64_t period) {
    vkrt_barrier();
    psx_shown_log_begin(&s_vk_shown_log);
    s_shown_first = first;
    s_shown_period = period;
    s_shown_epoch = SDL_GetPerformanceCounter();
}
void vk_renderer_shown_log_end(void) {
    vkrt_barrier();
    s_vk_shown_log.on = 0;
}
int vk_renderer_shown_log_take(PsxShownPicture *out, int room, unsigned *lost) {
    vkrt_barrier();
    if (lost)
        *lost = s_vk_shown_log.lost;
    return out && room > 0 ? (int)psx_shown_log_take(&s_vk_shown_log, out, (uint32_t)room) : 0;
}
uint64_t vk_renderer_shown_captures(void) {
    vkrt_barrier();
    return s_base_count;
}

static void recorded_clear(VkRecordedScene *s) {
    for (int k = 0; k < VK_HISTORY_TEXTURES; ++k)
        if ((s->refs[k / 64] >> (k % 64)) & 1u)
            if (!--s_recorded_textures[k].users)
                memset(&s_recorded_textures[k].locked, 0, sizeof(VkTileMask));
    s->refs[0] = s->refs[1] = 0;
    s->active = s->bad = s->nt = s->nc = s->world = 0;
    s->has_effects = s->world_end = 0;
    s->uv_center_status = 0;
    s->water_tick = s->effect_tick = -1;
    s->index.count = -1;
    s->panorama = VK_NULL_HANDLE;
    s->sky_texture = -1;
    s->flash[0] = s->flash[1] = 0.f;
}
static void recorded_free(VkRecordedScene *s) {
    recorded_clear(s);
    free(s->commands.data);
    free(s->vertices.data);
    free(s->triangles.data);
    free(s->index.storage.data);
    *s = (VkRecordedScene){0};
}
#include "gpu_vk_color_between.c.inc"
static void between_invalidate(void) {
    color_reset();
    for (int i = 0; i < VK_WIDE_GAME_SURF; ++i)
        for (int band = 0; band < 2; ++band)
            recorded_clear(&s_building[i][band]);
    recorded_clear(&s_last_scene);
    recorded_clear(&s_now_scene);
    memset(&s_motion_camera, 0, sizeof s_motion_camera);
    s_pair_moving = 0;
    s_extra_cost = s_cost_sample = s_costly_until = 0;
    s_last_native_deadline = 0;
    ++s_cadence_epoch;
    memset(&s_cadence,0,sizeof s_cadence);
    s_last_drawn_bracket = s_match_bracket = 0;
    ++s_bracket;
}
static void between_shutdown(void) {
    between_invalidate();
    for (unsigned i = 0; i < sizeof s_mark_uncovered / sizeof *s_mark_uncovered; ++i) {
        if (s_mark_uncovered[i]) p_vkDestroyPipeline(s_dev, s_mark_uncovered[i], NULL);
        s_mark_uncovered[i] = VK_NULL_HANDLE;
    }
    for (int i = 0; i < VK_WIDE_GAME_SURF; ++i)
        for (int band = 0; band < 2; ++band)
            recorded_free(&s_building[i][band]);
    recorded_free(&s_last_scene);
    recorded_free(&s_now_scene);
    if (s_recorded_pool)
        p_vkDestroyDescriptorPool(s_dev, s_recorded_pool, NULL);
    s_recorded_pool = VK_NULL_HANDLE;
    s_recent_texture = -1;
    for (int i = 0; i < VK_HISTORY_TEXTURES; ++i) {
        VkRecordedTexture *t = &s_recorded_textures[i];
        if (t->view)
            p_vkDestroyImageView(s_dev, t->view, NULL);
        if (t->image)
            p_vkDestroyImage(s_dev, t->image, NULL);
        if (t->memory)
            p_vkFreeMemory(s_dev, t->memory, NULL);
        *t = (VkRecordedTexture){0};
    }
    for (int i = 0; i < VK_FRAMES; ++i) {
        VkReplayBuffer *b = &s_replay_buffers[i];
        if (b->map)
            p_vkUnmapMemory(s_dev, b->memory);
        if (b->buffer)
            p_vkDestroyBuffer(s_dev, b->buffer, NULL);
        if (b->memory)
            p_vkFreeMemory(s_dev, b->memory, NULL);
        *b = (VkReplayBuffer){0};
    }
    GpuTemporalBuffer *scratch[] = {&s_from_buf,
                                    &s_matches_buf,
                                    &s_old_from_buf,
                                    &s_old_to_buf,
                                    &s_gone_buf};
    for (unsigned i = 0; i < sizeof scratch / sizeof *scratch; ++i) {
        free(scratch[i]->data);
        *scratch[i] = (GpuTemporalBuffer){0};
    }
    gpu_temporal_mesh_workspace_release(&s_motion_workspace);
    free(s_vk_script.pictures);
    s_vk_script = (PsxShownScript){0};
    s_between_scripted = 0;
}
static int patchable(const VkRecordedTexture *t, const VkTileMask *needed, VkTileMask *dirty) {
    for (int y = 0; y < HISTORY_ROWS; ++y) {
        uint32_t missing = 0, read = needed->row[y];
        if (t->revision == s_raw_revision)
            read &= ~t->ready.row[y];
        while (read) {
            unsigned x = first_tile(read);
            uint32_t bit = UINT32_C(1) << x;
            read &= ~bit;
            if (t->stamp[y][x] == s_tile_stamp[y][x])
                continue;
            if (t->users && (t->locked.row[y] & bit))
                return 0;
            missing |= bit;
        }
        dirty->row[y] = missing;
    }
    return 1;
}
static VkTileMask recorded_footprint(uint32_t first, uint32_t count) {
    VkTileMask mask = {0};
    if (s_tb_retail) {
        memset(&mask, 0xff, sizeof mask);
        return mask;
    }
    int previous = -1;
    for (uint32_t vertex = first; vertex < first + count; vertex += 3) {
        const float *v = s_tmap[vertex].v;
        /* Animated materials can read other atlas cells and palettes outside their current UV rectangle. */
        if (v[33] != 0.f) { memset(&mask,0xff,sizeof mask); return mask; }
        int px = (int)v[8], py = (int)v[9], cx = (int)v[10], cy = (int)v[11], depth = (int)v[12];
        int key = (px >> 6) | ((py >> 8) << 4) | (depth << 5) | ((cx >> 4) << 7) | (cy << 13);
        if (key == previous)
            continue;
        previous = key;
        /* Texture windows, xBR and derivative-based filters can read outside a triangle's nominal UV bounds. */
        tile_rect(&mask, px, py, 64 << depth, 256);
        if (depth < 2) {
            const int words = depth ? 256 : 16;
            tile_rect(&mask, cx, cy, words, 1);
            int base = palette_first(cx, cy);
            if (base >= 0)
                tile_rect(&mask, cx, base, words, s_fade.rows);
        }
    }
    return mask;
}
static void patch_texture(VkRecordedTexture *t, VkCommandBuffer cb, VkTileMask *dirty) {
    VkImageCopy regions[32];
    unsigned count = 0;
    int opened = 0;
    for (int y = 0; y < HISTORY_ROWS; ++y)
        while (dirty->row[y]) {
            unsigned x = first_tile(dirty->row[y]), end = x + 1;
            while (end < HISTORY_COLS && (dirty->row[y] & (UINT32_C(1) << end)))
                ++end;
            uint32_t bits = tile_span(x, end - 1);
            int bottom = y + 1;
            while (bottom < HISTORY_ROWS && (dirty->row[bottom] & bits) == bits)
                ++bottom;
            for (int row = y; row < bottom; ++row) {
                dirty->row[row] &= ~bits;
                for (unsigned col = x; col < end; ++col)
                    t->stamp[row][col] = s_tile_stamp[row][col];
            }
            if (!opened) {
                img_to(cb, s_raw_img, &s_raw_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                img_to(cb, t->image, &t->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                opened = 1;
            }
            VkImageCopy *copy = &regions[count++];
            *copy = (VkImageCopy){0};
            copy->srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy->dstSubresource = copy->srcSubresource;
            copy->srcOffset = copy->dstOffset = (VkOffset3D){(int)x * HISTORY_TILE_W, y * HISTORY_TILE_H, 0};
            copy->extent = (VkExtent3D){(end - x) * HISTORY_TILE_W, (uint32_t)(bottom - y) * HISTORY_TILE_H, 1};
            const uint32_t bytes = copy->extent.width * copy->extent.height * sizeof(uint16_t);
            s_history_bytes += bytes;
            s_perf_cur.history_bytes += bytes;
            if (count == sizeof regions / sizeof *regions) {
                p_vkCmdCopyImage(cb, s_raw_img, s_raw_layout, t->image, t->layout, count, regions);
                count = 0;
                ++s_perf_cur.history_copies;
            }
        }
    if (!opened)
        return;
    if (count) {
        p_vkCmdCopyImage(cb, s_raw_img, s_raw_layout, t->image, t->layout, count, regions);
        ++s_perf_cur.history_copies;
    }
    img_to(cb, t->image, &t->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    img_to(cb, s_raw_img, &s_raw_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
static int recorded_texture(VkRecordedScene *scene, VkCommandBuffer cb, const VkTileMask *footprint) {
    VkTileMask all, dirty;
    if (!footprint) {
        memset(&all, 0xff, sizeof all);
        footprint = &all;
    }
    raw_tracking_resume();
    int first_free = s_recent_texture;
    if (first_free < 0 || !patchable(&s_recorded_textures[first_free], footprint, &dirty)) {
        first_free = -1;
        for (int i = 0; i < VK_HISTORY_TEXTURES; ++i) {
            if (i != s_recent_texture && patchable(&s_recorded_textures[i], footprint, &dirty)) {
                first_free = i;
                break;
            }
        }
        if (first_free < 0)
            return -1;
    }
    VkRecordedTexture *t = &s_recorded_textures[first_free];
    if (!t->set) {
        if (!s_recorded_pool) {
            VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_HISTORY_TEXTURES},
                                            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_HISTORY_TEXTURES}};
            VkDescriptorPoolCreateInfo pool = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            pool.maxSets = VK_HISTORY_TEXTURES;
            pool.poolSizeCount = 2;
            pool.pPoolSizes = sizes;
            VkDescriptorPool made;
            if (p_vkCreateDescriptorPool(s_dev, &pool, NULL, &made) != VK_SUCCESS)
                return -1;
            s_recorded_pool = made;
        }
        if (!t->image && !make_image(VK_FORMAT_R16_UINT, VRAM_W, VRAM_H,
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     VK_IMAGE_ASPECT_COLOR_BIT, &t->image, &t->memory, &t->view))
            return -1;
        VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = s_recorded_pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &s_dsl_tex;
        VkDescriptorSet set;
        if (p_vkAllocateDescriptorSets(s_dev, &alloc, &set) != VK_SUCCESS)
            return -1;
        VkDescriptorImageInfo image = {s_samp, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        p_vkUpdateDescriptorSets(s_dev, 1, &write, 0, NULL);
        bind_surface_data(set);
        t->set = set;
    }
    patch_texture(t, cb, &dirty);
    if (t->revision != s_raw_revision) {
        memset(&t->ready, 0, sizeof t->ready);
        t->revision = s_raw_revision;
    }
    for (int row = 0; row < HISTORY_ROWS; ++row) {
        t->ready.row[row] |= footprint->row[row];
        t->locked.row[row] |= footprint->row[row];
    }
    const uint64_t bit = UINT64_C(1) << (first_free % 64);
    if (!(scene->refs[first_free / 64] & bit)) {
        scene->refs[first_free / 64] |= bit;
        ++t->users;
    }
    s_recent_texture = first_free;
    return first_free;
}
static void between_clear(int surface, int top, int height, uint16_t color, VkDescriptorSet panorama,
                          const VkSkyParams *sky) {
    if (surface < 0 || surface >= VK_WIDE_GAME_SURF || top < 0 || height < 120 || top + height > VRAM_H)
        return;
    if (s_menu_frame) return;
    if (s_between_mode != 2) {
        s_color_scene[surface][top >= VRAM_H / 2 || top >= height] = ++s_color_serial;
        return;
    }
    VkRecordedScene *s = &s_building[surface][top >= VRAM_H / 2 || top >= height];
    recorded_clear(s);
    s->active = 1;
    s->width = s_wide_w;
    s->height = height;
    s->top = top;
    s->base_x = s_wide_base[surface];
    s->clear = color;
    s->panorama = panorama;
    s->sky = *sky;
    s->view = s_view;
    s->view.center_x += (float)(s_wide_offset + view_shift);
    const PsxCameraPresentBand *pose = psx_camera_present_find(s_present_bands[surface],top);
    s->camera = pose && psx_camera_present_contains(*pose,top,height) ? *pose : (PsxCameraPresentBand){0};
#ifdef PSX_HAS_GAME_HOST
    s->material_tick = gpu_scene_tick();
    s->atmosphere = s_weather.current[surface][top >= 240];
#endif
    if (panorama && sky->fog[3] == 0.f) {
        s->sky_texture = recorded_texture(s, begin_oneshot(), NULL);
        if (s->sky_texture < 0)
            s->bad = 1;
    }
}
/* Capture the untruncated material clock before the GPU vertex loses its high bits. */
static void between_material(int surface, const GpuSceneMaterial *art) {
    if ((unsigned)surface >= VK_WIDE_GAME_SURF || s_between_drawing) return;
    for (int band = 0; band < 2; ++band) {
        VkRecordedScene *scene = &s_building[surface][band];
        if (!scene->active || scene->top > s_da_y2 || scene->top + scene->height <= s_da_y1) continue;
        if (art->tag == 1.f) gpu_scene_note_tick(&scene->water_tick,art->tick);
        if (gpu_scene_animated_art(art->tag) || art->tag == 8.f)
            gpu_scene_note_tick(&scene->effect_tick,art->tick);
    }
}

/* The sprite matcher recognises a card by exact side coordinates and depths. Reversing pitch from
 * clip coordinates rounds those values differently at the top and bottom of a side. */
static void record_sprite_side(GpuTemporalTriangle *face, int corner, float x, float depth, float center, int offset) {
    const float focal = s_view.focal_x, yaw = s_view.yaw_sin;
    if (focal <= 1.f || !isfinite(x + depth)) return;
    float position = x;
    if (fabsf(yaw) > 1.e-7f) {
        const float ray = (x - center) / focal;
        const float denominator = s_view.yaw_cos - ray * yaw;
        if (denominator < .5f || denominator > 2.f) return;
        position = center + focal * ((ray * s_view.yaw_cos + yaw) / denominator);
    }
    face->x[corner] = position + (float)offset;
    face->depth[corner] = psx_turned_depth(x, depth, yaw, s_view.yaw_cos, center, focal);
}

static void record_batch(VkRecordedScene *s, VkCommandBuffer cb, int tex, uint32_t first, uint32_t n, int xoff,
                         int semi, int mask, int check, int filter, const int *twin,
                         const VkTextureSpan *spans, uint32_t span_count, const VkTileMask *shared_footprint) {
    const int top = SDL_max(s_da_y1, s->top), end = SDL_min(s_da_y2 + 1, s->top + s->height);
    if (!s->active || s->bad || top >= end || !n)
        return;
    const int triangles = (int)(n / 3);
    const int commands_count = (int)span_count;
    if (n % 3 || triangles > GPU_TEMPORAL_MAX_TRIANGLES - s->nt || commands_count > VK_HISTORY_COMMANDS - s->nc) {
        s->bad = 1;
        return;
    }
    VkHistoryCommand *commands = gpu_temporal_reserve(&s->commands, (size_t)(s->nc + commands_count) * sizeof(*commands));
    VkHistoryVertex *vertices = gpu_temporal_reserve(&s->vertices, (size_t)(s->nt + triangles) * 3 * sizeof(*vertices));
    GpuTemporalTriangle *faces = gpu_temporal_reserve(&s->triangles, (size_t)(s->nt + triangles) * sizeof(*faces));
    if (!commands || !vertices || !faces) {
        s->bad = 1;
        return;
    }
    int raw = -1;
    if (tex) {
        VkTileMask footprint = shared_footprint ? *shared_footprint : recorded_footprint(first, n);
        raw = recorded_texture(s, cb, &footprint);
    }
    if (tex && raw < 0) {
        s->bad = 1;
        return;
    }
    int command_index = s->nc;
    VkHistoryCommand *command = &commands[command_index];
    s->nc += commands_count;
    const float pitch_x = s->base_x + s_view.center_x + (float)xoff;
    *command = (VkHistoryCommand){.first = s->nt,
                                  .pitch_offset = pitch_x - s->view.center_x,
                                  .count = triangles,
                                  .textured = tex,
                                  .texture = raw,
                                  .retail = tex && s_tb_retail,
                                  .nearest = tex && s_batch_nearest,
                                  .palette = tex ? (int)s_batch_palette : 0,
                                  .held = tex && s_tb_held,
                                  .sorted = tex && s_tb_world,
                                  .gap = tex && s_tb_gap,
                                  .grown = tex && s_tb_grown,
                                  .semi = semi,
                                  .mask = mask,
                                  .check = check,
                                  .filter = filter,
                                  .left = view_pad_left,
                                  .right = s->width - view_pad_right,
                                  .top = top - s->top,
                                  .end = end - s->top};
    if (twin)
        memcpy(command->twin, twin, sizeof command->twin);
    if (spans) {
        /* Keep insertion points for departed surfaces and effects in the original command order. */
        const VkHistoryCommand descriptor = *command;
        for (uint32_t span = 0; span < span_count; ++span) {
            const uint32_t begin = spans[span].first;
            const uint32_t limit = span + 1 < span_count ? spans[span + 1].first : n;
            commands[command_index + span] = descriptor;
            commands[command_index + span].first = s->nt + (int)(begin / 3);
            commands[command_index + span].count = (int)((limit - begin) / 3);
        }
        command->group_end = s->nc;
    }
    uint64_t material = UINT64_C(14695981039346656037);
    const int keys[] = {tex, semi, mask, check, filter};
    material = gpu_temporal_material_hash(material, keys, sizeof keys);
    material = gpu_temporal_material_hash(material, command->twin, sizeof command->twin);
    const float pitch_y = (float)(s_off_y - s->top);
    for (int tri = 0; tri < triangles; ++tri) {
        if (spans && command_index + 1 < s->nc && s->nt + tri == commands[command_index + 1].first)
            ++command_index;
        const unsigned base = first + 3u * tri;
        GpuTemporalTriangle *face = &faces[s->nt + tri];
        *face = (GpuTemporalTriangle){0};
        face->material = material;
        face->modelled = 1;
        for (int j = 0; j < 3; ++j) {
            VkHistoryVertex *saved = &vertices[(s->nt + tri) * 3 + j];
            float *xx, *yy, *w, *z;
            int world;
            uint64_t id;
            if (tex) {
                saved->tex = s_tmap[base + j];
                float *v = saved->tex.v;
                xx = v + 19;
                yy = v + 20;
                w = v + 21;
                z = v + 23;
                id = v[24] > 1.5f ? 0 : s_tex_vertex_history[base + j].polygon;
                /* Panorama tiles share one ray projection. Moving them as world triangles opens seams. */
                world = !command->retail && v[24] > .5f;
                if (!j && gpu_scene_animated_art(v[33])) s->has_effects = 1;
                if (v[24] > 1.5f) {
                    const uint32_t actor = s_tex_vertex_history[base + j].sprite.actor;
                    face->sprite = actor ? (int)actor : 1;
                    if (!j) {
                        gpu_temporal_effect_cells(face,v,v[33]);
                        const float rows = v[17] - v[15] + 1.f;
                        if (actor && rows >= 1.f && rows <= 256.f) face->sprite_height = (uint16_t)rows;
                    }
                    face->modelled = 0;
                }
                face->q[j] = v[22] > 1.5f ? -1.0f : v[18];
                face->material = gpu_temporal_material_hash(face->material, v + 2, 2 * sizeof(float));
                if (!j)
                    face->material = gpu_temporal_material_hash(face->material, v + 8, 10 * sizeof(float));
            } else {
                saved->geo = s_vmap[base + j];
                Vert *v = &saved->geo;
                if (v->a >= 2.f) {
                    s->flash[v->g > 0.f] = v->a;
                    gpu_scene_note_tick(&s->effect_tick,s->material_tick);
                }
                xx = &v->visual_x;
                yy = &v->visual_y;
                w = &v->visual_w;
                z = &v->visual_z;
                id = s_flat_vertex_id[base + j];
                world = id != 0 || *z > 0;
                face->material = gpu_temporal_material_hash(face->material, &v->r, 3 * sizeof(float));
            }
            face->world |= world;
            *xx += (float)xoff * *w;
            *yy -= (float)s->top * *w;
            /* Match in the yaw-only projection. A phase uses one interpolated pitch for the whole world. */
            if (world)
                rotate_scene_pitch(s_view.focal_y, pitch_x, pitch_y + 120.f, pitch_y + s_view.horizon,
                                    -s_view.pitch_sin, s_view.pitch_cos, xx, yy, w, z);
            if (*w > 1.0e-5f && isfinite(*w)) {
                face->x[j] = *xx / *w;
                face->y[j] = *yy / *w;
                if (*z > 0 && *w > *z) {
                    face->depth[j] = 16.0f * *w / (*w - *z);
                    if (world && face->sprite)
                        record_sprite_side(face, j, s_tex_vertex_history[base + j].sprite.source_x,
                                           saved->tex.v[31], s->base_x + s_view.center_x, xoff);
                }
            } else
                face->q[j] = -1.0f;
            if (!id || (id & PSX_NEAR_IDENTITY))
                face->modelled = 0;
            for (int axis = 0; axis < 3; ++axis)
                face->model[j][axis] = (int16_t)(id >> (16 * axis));
        }
        if (face->q[0] < 0 || face->q[1] < 0 || face->q[2] < 0) {
            const int explicit_near = tex && vertices[(s->nt + tri) * 3].tex.v[22] > 1.5f;
            /* A signed projection excludes interpolation, but genuine model corners identify the face. */
            if (!explicit_near) face->modelled = 0;
            face->q[0] = face->q[1] = face->q[2] = -1;
        } else if (tex) {
            for (int j = 0; j < 3; ++j)
                vertices[(s->nt + tri) * 3 + j].tex.v[18] = s_tex_phase_q[base+j];
            if (face->world && signbit(s_tex_phase_q[base])) {
                if (!s->uv_center_status) {
                    s->uv_center_x = pitch_x;
                    s->uv_center_status = 1;
                } else if (s->uv_center_x != pitch_x) s->uv_center_status = -1;
                if (s_view.yaw_sin != s->view.yaw_sin || s_view.yaw_cos != s->view.yaw_cos ||
                    s_view.focal_x != s->view.focal_x) s->uv_center_status = -1;
            }
        }
        if (tex && face->world && face->modelled) {
            const VkHistoryVertex *corners = vertices+(s->nt+tri)*3;
            const float *first_vertex = corners[0].tex.v;
            if (psx_world_flow_material(first_vertex[33],first_vertex[11])) {
                const float xy[] = {first_vertex[37],first_vertex[38],corners[1].tex.v[37],corners[1].tex.v[38],
                                    corners[2].tex.v[37],corners[2].tex.v[38]};
                face->material = gpu_temporal_flow_material(material,first_vertex[11],xy);
            }
            face->world_anchor = s_tex_anchors[base/3];
            face->model_shape = gpu_temporal_twin_shape(face);
        }
        if (face->sprite)
            face->material = gpu_temporal_material_hash(face->material, &face->sprite, sizeof face->sprite);
        if (face->world) {
            if (!s->world) s->first_world_command = command_index;
            s->world_end = command_index + 1;
            ++s->world;
        }
    }
    s->nt += triangles;
}
static void between_batch(VkCommandBuffer cb, int surface, int textured, uint32_t first, uint32_t n, int xoff, int semi,
                          int mask, int check, int filter, const int *window) {
    if ((unsigned)surface >= VK_WIDE_GAME_SURF || s_between_drawing)
        return;
    for (int band = 0; band < 2; ++band) {
        VkRecordedScene *s = &s_building[surface][band];
        if (s->active)
            record_batch(s, cb, textured, first, n, xoff, semi, mask, check, filter, window, NULL, 1, NULL);
    }
}
/* All subranges must have chosen this same snapshot on the ordinary path. */
static int between_sorted_batch(VkCommandBuffer cb, int surface, uint32_t first, uint32_t count, int xoff,
                                int semi, int mask, int check, int filter, const int *window) {
    if (!uniform_world_batch() || (unsigned)surface >= VK_WIDE_GAME_SURF || s_between_drawing ||
        count > VK_TBUF_VERTS || count % 3) return 0;
    int active = 0;
    for (int band = 0; band < 2; ++band) {
        const VkRecordedScene *scene = &s_building[surface][band];
        if (!scene->active || scene->bad || SDL_max(s_da_y1, scene->top) >= SDL_min(s_da_y2 + 1, scene->top + scene->height))
            continue;
        if (s_tex_span_count > (unsigned)(VK_HISTORY_COMMANDS - scene->nc) ||
            count / 3 > (unsigned)(GPU_TEMPORAL_MAX_TRIANGLES - scene->nt)) return 0;
        ++active;
    }
    if (!active) return 1;

    raw_tracking_resume();
    if (s_recent_texture < 0 || !s_recorded_textures[s_recent_texture].set) return 0;
    const VkTileMask footprint = recorded_footprint(first, count);
    VkTileMask dirty;
    if (!patchable(&s_recorded_textures[s_recent_texture], &footprint, &dirty)) return 0;
    /* A larger joint allocation must not turn a recoverable span into an invalid scene. */
    for (int band = 0; band < 2; ++band) {
        VkRecordedScene *scene = &s_building[surface][band];
        if (!scene->active || scene->bad || SDL_max(s_da_y1, scene->top) >= SDL_min(s_da_y2 + 1, scene->top + scene->height))
            continue;
        const size_t triangles = (size_t)scene->nt + count / 3;
        if (!gpu_temporal_reserve(&scene->commands, ((size_t)scene->nc + s_tex_span_count) * sizeof(VkHistoryCommand)) ||
            !gpu_temporal_reserve(&scene->vertices, triangles * 3 * sizeof(VkHistoryVertex)) ||
            !gpu_temporal_reserve(&scene->triangles, triangles * sizeof(GpuTemporalTriangle))) return 0;
    }
    for (int band = 0; band < 2; ++band)
        record_batch(&s_building[surface][band], cb, 1, first, count, xoff, semi, mask, check, filter,
                     window, s_tex_spans, s_tex_span_count, &footprint);
    return 1;
}

static int seal_scene(int surface, int top, int height) {
    if ((unsigned)surface >= VK_WIDE_GAME_SURF || height < 1)
        return 0;
    VkRecordedScene *builder = &s_building[surface][top >= VRAM_H / 2 || top >= height];
    if (!builder->active || builder->top != top || builder->height != height)
        return 0;
    VkRecordedScene reuse = s_last_scene;
    s_last_scene = s_now_scene;
    s_now_scene = *builder;
    *builder = reuse;
    recorded_clear(builder);
    if (s_now_scene.bad || !s_now_scene.nt || !s_now_scene.world)
        s_now_scene.active = 0;
    ++s_bracket;
    s_vk_previous_cycle = s_vk_current_cycle;
    s_vk_current_cycle = s_vk_cycle;
    ++s_base_count;
    s_pair_moving = 0;
    return s_now_scene.active && s_last_scene.active && s_now_scene.width == s_last_scene.width &&
           s_now_scene.height == s_last_scene.height;
}
static void between_native(int surface, int top, int height) {
    if (s_between_mode != 2) {
        color_native(surface, top, height);
        return;
    }
    const uint64_t previous = s_bracket;
    seal_scene(surface, top, height);
    if (previous != s_bracket) s_last_native_deadline = 0;
    s_last_drawn_bracket = s_bracket;
}
static int match_bracket(void) {
    if (s_match_bracket == s_bracket)
        return s_pair_moving;
    s_match_bracket = s_bracket;
    s_pair_moving = 0;
    const int n = s_now_scene.nt, p = s_last_scene.nt;
    if (!s_last_scene.active || !s_now_scene.active || !n || !p || s_now_scene.width != s_last_scene.width ||
        s_now_scene.height != s_last_scene.height)
        return 0;
    GpuTemporalTriangle *from = gpu_temporal_reserve(&s_from_buf, (size_t)n * sizeof *from);
    int *matches = gpu_temporal_reserve(&s_matches_buf, (size_t)n * sizeof *matches);
    GpuTemporalTriangle *old = gpu_temporal_reserve(&s_old_from_buf, (size_t)p * sizeof *old);
    GpuTemporalTriangle *to = gpu_temporal_reserve(&s_old_to_buf, (size_t)p * sizeof *to);
    int *gone = gpu_temporal_reserve(&s_gone_buf, (size_t)p * sizeof *gone);
    if (!from || !matches || !old || !to || !gone)
        return 0;
    GpuTemporalTriangle *last = s_last_scene.triangles.data, *now = s_now_scene.triangles.data;
    const unsigned buckets = gpu_temporal_match_buckets(p,n);
    const GpuTemporalMeshIndices indices = {
        gpu_temporal_scene_index(&s_last_scene.index,last,p,buckets),
        gpu_temporal_scene_index(&s_now_scene.index,now,n,buckets)};
    int *source = gpu_temporal_reserve(&s_motion_workspace.source_matches,(size_t)n*sizeof *source);
    if (source && gpu_temporal_world_pairs_indexed(last,p,now,n,source,&s_motion_workspace.world_pairs,
                                                 indices.before,indices.now))
        memcpy(matches,source,(size_t)n*sizeof *matches);
    else source = NULL;
    gpu_temporal_match_cached_from_source(last,p,now,n,matches,&s_last_scene.index,&s_now_scene.index,
                                          &s_motion_workspace.reverse_index,source!=NULL);
    memset(&s_motion_stats, 0, sizeof s_motion_stats);
    s_pair_moving = gpu_temporal_mesh_prepare_scene_with_pose(last,p,now,n,matches,from,&s_motion_stats,old,to,gone,
        &s_motion_camera,&s_motion_workspace,NULL,0,0,NULL,NULL,source,indices.before && indices.now ? &indices : NULL);
    if (!s_pair_moving && gpu_scene_animated(s_last_scene.water_tick,s_now_scene.water_tick,
                                               s_last_scene.effect_tick,s_now_scene.effect_tick)) {
        for (int i = 0; i < n; ++i)
            if (matches[i] >= 0 && now[i].world) { s_pair_moving = 1; break; }
    }
    if (!s_pair_moving && s_now_scene.panorama && s_last_scene.panorama == s_now_scene.panorama &&
        memcmp(s_last_scene.sky.camera, s_now_scene.sky.camera, sizeof s_now_scene.sky.camera))
        s_pair_moving = 1;
    return s_pair_moving;
}

static int replay_buffer(VkReplayBuffer *b, size_t needed) {
    if (b->room >= needed)
        return 1;
    VkReplayBuffer made = {0};
    made.room = SDL_max(needed, b->room + b->room / 2);
    if (!create_mapped_buffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, made.room, &made.buffer, &made.memory, &made.map))
        return 0;
    if (b->map)
        p_vkUnmapMemory(s_dev, b->memory);
    if (b->buffer)
        p_vkDestroyBuffer(s_dev, b->buffer, NULL);
    if (b->memory)
        p_vkFreeMemory(s_dev, b->memory, NULL);
    *b = made;
    return 1;
}
/* Signed near-plane corners keep clip coordinates until the GPU clips the whole triangle. */
static int replay_near(const VkHistoryVertex *vertices, const GpuTemporalTriangle *from,
                       float alpha, PsxViewPoint placed[3]) {
    if (s_motion_camera.inliers < GPU_TEMPORAL_CAMERA_MIN_INLIERS) return 0;
    for (int j = 0; j < 3; ++j) {
        const float *point = vertices[j].tex.v + 19;
        const float depth = point[2];
        double x, y, weight;
        if (!gpu_temporal_near_share(from,j,&x,&y,&weight) &&
            (fabsf(depth) < 1.e-6f || !gpu_temporal_camera_project_h(&s_motion_camera,
                 point[0]/depth,point[1]/depth,depth,&x,&y,&weight))) return 0;
        const double prior = (1.0 - alpha) * depth;
        placed[j] = (PsxViewPoint){(float)(prior*x + alpha*point[0]), (float)(prior*y + alpha*point[1]),
                                   (float)(prior*weight + alpha*depth)};
        if (!isfinite(placed[j].x + placed[j].y + placed[j].w)) return 0;
    }
    return 1;
}

typedef struct {
    unsigned first, count;
    const uint32_t *projected_first;
} VkPriorReplayRange;

static void remember_prior_depth(VkPriorDepthDraw draw, const VkPriorReplayRange *range) {
    draw.covered_first = s_prior_covered_count;
    const uint32_t *remap = range->projected_first;
    const uint32_t first_projected = remap ? remap[0] : 0;
    for (unsigned i = 0; i < range->count; ++i) {
        if (!s_prior_coverable[range->first + i]) continue;
        const uint32_t first = remap ? remap[i] - first_projected : 3 * i;
        const uint32_t end = remap ? remap[i + 1] - first_projected : first + 3;
        if (first == end) continue;
        if (s_prior_covered_count > draw.covered_first) {
            VkPriorSpan *span = &s_prior_covered[s_prior_covered_count - 1];
            if (span->first + span->count == first) {
                span->count += end - first;
                continue;
            }
        }
        s_prior_covered[s_prior_covered_count++] = (VkPriorSpan){first, end - first};
    }
    draw.covered_count = s_prior_covered_count - draw.covered_first;
    s_prior_depth[s_prior_depth_count++] = draw;
}

static void prior_base_pipeline(VkCommandBuffer cb, int program) {
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, get_pipeline(program, 0, 0, VK_PRIOR_COLOR_STENCIL, 0));
    p_vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
}

enum ReplayLayer { CURRENT_SCENE, PREVIOUS_SURFACES, PREVIOUS_EFFECTS };
static void replay_draw_range(VkCommandBuffer cb, VkRecordedScene *s, const VkHistoryCommand *cmd,
                             int old_layer, VkProjectedRange stream_range, const VkPriorReplayRange *prior) {
    const uint32_t count = stream_range.count;
    VkRect2D rect = {{cmd->left * s_scale, cmd->top * s_scale},
                     {(uint32_t)((cmd->right - cmd->left) * s_scale), (uint32_t)((cmd->end - cmd->top) * s_scale)}};
    p_vkCmdSetScissor(cb, 0, 1, &rect);
    p_vkCmdBindVertexBuffers(cb, 0, 1, &stream_range.buffer, &stream_range.offset);
    if (!cmd->textured) {
        GeoPush push = {px_shift(), 0, (float)s->width / 2, 1};
        if (prior) {
            remember_prior_depth((VkPriorDepthDraw){stream_range.buffer, stream_range.offset,
                rect, count, VK_NULL_HANDLE, {.flat = push}}, prior);
            prior_base_pipeline(cb, 0);
        } else bind_masked(cb, 0, 0, cmd->semi < 0 ? 0 : cmd->semi + 1, cmd->check, cmd->mask);
        p_vkCmdPushConstants(cb, s_pl_geo, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof push, &push);
        p_vkCmdDraw(cb, count, 1, 0, 0);
    } else {
        TexPush push = {0};
        push.shift = px_shift();
        push.xhalf = (float)s->width / 2;
        push.visual = 1;
        if (cmd->nearest) push.shape[0] = -1;
        palette_push(&push, s->base_x + s_view.center_x);
        if (cmd->held) {
            push.grown[3] = 3;
            if (s_sprite_depth_read && !cmd->mask && !cmd->check && cmd->semi < 0) {
                p_vkCmdEndRenderPass(cb);
                const int surface = wide_surf_for(VK_INTERMEDIATE_BASE);
                const TexVert *stream = stream_range.vertices;
                sprite_snapshot(cb, surface, stream, count, 0, cmd->top, cmd->end, &push);
                wide_pass_for(cb, surface, 0, s->height - 1);
                p_vkCmdSetScissor(cb, 0, 1, &rect);
                p_vkCmdBindVertexBuffers(cb, 0, 1, &stream_range.buffer, &stream_range.offset);
            }
        }
        if (cmd->retail && s_retail.set) retail_bind(cb,&push,0,0);
        push.filter = cmd->filter;
        push.maskset = cmd->mask;
        memcpy(push.twin, cmd->twin, sizeof push.twin);
        p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pl_tex, 0, 1,
                                  &s_recorded_textures[cmd->texture].set, 0, NULL);
        if (cmd->gap)
            gap_underlay(cb, &push, 0, count, cmd->grown);
        if (cmd->grown)
            return;
        if (prior) {
            remember_prior_depth((VkPriorDepthDraw){stream_range.buffer, stream_range.offset,
                rect, count, s_recorded_textures[cmd->texture].set, {.textured = push}}, prior);
            prior_base_pipeline(cb, texture_program(&push, 1));
            push.semipass = 0;
            push.semi = -1;
            p_vkCmdPushConstants(cb, s_pl_tex, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof push, &push);
            p_vkCmdDraw(cb, count, 1, 0, 0);
            return;
        }
        if (cmd->held && !old_layer && cmd->check)
            sprite_depth_pass(cb, &push, 0, count, cmd->semi, 1);
        if (cmd->sorted)
            world_prepass(cb, &push, 0, count, cmd->semi, cmd->check);
        if (cmd->palette) {
            /* The recorded CLUT rows all write one stencil value, including any fade rows. */
            bind_masked(cb,texture_program(&push,cmd->sorted ? 7 : 1),0,0,0,(cmd->palette & 1) != 0);
            push.semi = -1;
            push.semipass = 0;
            p_vkCmdPushConstants(cb,s_pl_tex,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof push,&push);
            p_vkCmdDraw(cb,count,1,0,0);
        } else if (cmd->mask && cmd->semi < 0)
            draw_texture_range(cb, &push, 0, count, cmd->semi, cmd->check, cmd->mask);
        else {
            const TexVert *stream = stream_range.vertices;
            uint32_t first = 0;
            DirtyRect bounds = {0};
            for (uint32_t j = 0; j < count; j += 3) {
                DirtyRect box = {0};
                for (int k = 0; k < 3; ++k) {
                    const float *v = stream[j + k].v;
                    if (!(v[21] > 0.0001f)) {
                        rect_add(&box, -32768, -32768, 32768, 32768);
                        break;
                    }
                    const float x = fminf(32768, fmaxf(-32768, v[19] / v[21])),
                                y = fminf(32768, fmaxf(-32768, v[20] / v[21]));
                    rect_add(&box, (int)floorf(x), (int)floorf(y), (int)ceilf(x), (int)ceilf(y));
                }
                if (j > first && (cmd->semi >= 0 || rect_intersects(&bounds, box.x0, box.y0, box.x1, box.y1))) {
                    draw_texture_range(cb, &push, first, j - first, cmd->semi, cmd->check, cmd->mask);
                    first = j;
                    rect_clear(&bounds);
                }
                rect_add(&bounds, box.x0, box.y0, box.x1, box.y1);
            }
            draw_texture_range(cb, &push, first, count - first, cmd->semi, cmd->check, cmd->mask);
        }
        if (cmd->held && !old_layer && !cmd->check)
            sprite_depth_pass(cb, &push, 0, count, cmd->semi, 0);
    }
}

/* Recover the old picture weight from its placed yaw-only corner, without changing mesh q. */
static int replay_uv_q(const VkHistoryVertex *vertices, const GpuTemporalTriangle *from,
                        const GpuTemporalTriangle *placed, float alpha, float output[3]) {
    if (!signbit(vertices[0].tex.v[18])) {
        memcpy(output, placed->q, sizeof placed->q);
        return 1;
    }
    if (s_last_scene.uv_center_status != 1 || s_now_scene.uv_center_status != 1) return 0;
    const PsxViewRotation *view = &s_last_scene.view;
    float preceding[3] = {from->q[0], from->q[1], from->q[2]};
    if (fabsf(view->yaw_sin) > 1.e-7f && view->focal_x > 0.f) {
        const int flat = preceding[0] == 0.f && preceding[1] == 0.f && preceding[2] == 0.f;
        const float center = s_last_scene.uv_center_x;
        for (int j = 0; j < 3; ++j) {
            const float w = from->w[j] != 0.f ? from->w[j] : 1.f;
            const float q = flat ? 1.f : preceding[j];
            const float ray = (from->x[j] / w - center) / view->focal_x;
            const float inverse_forward = view->yaw_cos + ray * view->yaw_sin;
            if (!(w > 0.f && q > 0.f && q <= 1.f && inverse_forward >= .5f && inverse_forward <= 2.f)) {
                memset(preceding, 0, sizeof preceding);
                break;
            }
            preceding[j] = q * inverse_forward;
        }
    }
    for (int j = 0; j < 3; ++j) {
        const double current = fabsf(vertices[j].tex.v[18]);
        output[j] = (float)(preceding[j] + (current - preceding[j]) * alpha);
    }
    return 1;
}

typedef struct {
    const VkHistoryCommand *command;
    VkProjectedRange range;
} VkPreparedDraw;

/* The current bracket and a retired WSI slot own these ranges until show_between consumes them. */
static struct {
    VkPreparedDraw draw[VK_HISTORY_COMMANDS];
    uint64_t bracket, cutoff, estimate;
    uint32_t slot;
    size_t bytes;
    float alpha;
    int ready, count, boundary[4];
} s_prepared_current;

static void replay_current_range(VkCommandBuffer cb, VkRecordedScene *s, const VkHistoryCommand *command,
                                 int old_layer, VkProjectedRange range, const VkPriorReplayRange *prior) {
    if (cb) {
        replay_draw_range(cb, s, command, old_layer, range, prior);
        return;
    }
    if (s_prepared_current.count == VK_HISTORY_COMMANDS) {
        s_projection_prepare_failed = 1;
        return;
    }
    s_prepared_current.draw[s_prepared_current.count++] = (VkPreparedDraw){command, range};
}

static void replay_layer(VkCommandBuffer cb, VkReplayBuffer *storage, size_t *used, VkRecordedScene *s, float alpha,
                         const PsxViewRotation *view, enum ReplayLayer layer, int begin, int end, int track_prior) {
    const int old_layer = layer != CURRENT_SCENE;
    const GpuScenePhase phase = gpu_scene_phase(alpha,s_last_scene.material_tick,s_now_scene.material_tick,
        s_last_scene.water_tick,s_now_scene.water_tick,s_last_scene.effect_tick,s_now_scene.effect_tick);
    const VkHistoryCommand *cmds = s->commands.data;
    const VkHistoryVertex *vertices = s->vertices.data;
    const GpuTemporalTriangle *faces = s->triangles.data;
    const GpuTemporalTriangle *from = old_layer ? s_old_from_buf.data : s_from_buf.data,
                              *to = old_layer ? s_old_to_buf.data : faces;
    const int *gone = s_gone_buf.data;
    /* A split or clipped face changes the starting vertex of each remaining range. */
    uint32_t span_offsets[VK_HISTORY_COMMANDS + 1];
    for (int c = begin; c < end;) {
        if (!cb && (s_projection_prepare_failed || SDL_GetPerformanceCounter() >= s_prepared_current.cutoff)) {
            s_projection_prepare_failed = 1;
            return;
        }
        const int group_first = c;
        const VkHistoryCommand *cmd = &cmds[c++];
        const float center_x = view->center_x + cmd->pitch_offset;
        if (cmd->group_end > c && cmd->group_end <= end)
            c = cmd->group_end;
        const int groups = c - group_first;
        const int face_end = cmds[c-1].first + cmds[c-1].count;
        if (layer == PREVIOUS_SURFACES && cmd->semi >= 0) continue;
        if (layer == PREVIOUS_EFFECTS && (!cmd->held || !cmd->textured || cmd->semi != 1 || cmd->check)) continue;
        const VkDeviceSize offset = *used;
        const size_t stride = cmd->textured ? sizeof(TexVert) : sizeof(Vert);
        uint32_t count = 0;
        span_offsets[0] = 0;
        int span = group_first;
        for (int f = cmd->first; f < face_end; ++f) {
            if (span + 1 < c && f == cmds[span+1].first) {
                ++span;
                span_offsets[span-group_first] = count;
            }
            if (old_layer && (!gone[f] || !faces[f].world || faces[f].q[0] < 0)) continue;
            if (layer == PREVIOUS_SURFACES && faces[f].sprite) continue;
            if (layer == PREVIOUS_EFFECTS && (!faces[f].sprite || vertices[3*f].tex.v[33] > -1048577.f ||
                gpu_temporal_sprite_replaced(s_now_scene.triangles.data,s_now_scene.nt,&to[f]))) continue;
            GpuTemporalTriangle placed;
            const int move = faces[f].world && faces[f].q[0] >= 0.f && faces[f].q[1] >= 0.f && faces[f].q[2] >= 0.f;
            PsxViewPoint near_points[3];
            const int near_face = !move && !old_layer && cmd->textured && gpu_temporal_mesh_near(&faces[f]) &&
                vertices[3*f].tex.v[22] > 1.5f && replay_near(vertices+3*f, &from[f], alpha, near_points);
            if (move)
                gpu_temporal_lerp(&from[f], &to[f], alpha, &placed);
            if (old_layer && move && !gpu_temporal_mesh_facing(&faces[f], &placed))
                continue;
            int affine_uv = 0, perspective_uv = 0;
            float uv_q[3];
            if (move && !old_layer && cmd->textured &&
                replay_uv_q(vertices+3*f, &from[f], &placed, alpha, uv_q)) {
                affine_uv = uv_q[0] == 0.f && uv_q[1] == 0.f && uv_q[2] == 0.f;
                perspective_uv = uv_q[0] > 1.0e-7f && uv_q[1] > 1.0e-7f &&
                    uv_q[2] > 1.0e-7f && isfinite(uv_q[0] + uv_q[1] + uv_q[2]);
            }
            if (track_prior) s_prior_coverable[count / 3] = faces[f].modelled && gone[f] == 1;
            for (int j = 0; j < 3; ++j) {
                unsigned char *dst = (unsigned char *)storage->map + *used;
                const VkHistoryVertex *src = &vertices[f * 3 + j];
                memcpy(dst, src, stride);
                float *x, *y, *w, *z;
                if (cmd->textured) {
                    float *v = ((TexVert *)dst)->v;
                    if (faces[f].q[j] >= 0.f) v[18] = faces[f].q[j];
                    if (layer == PREVIOUS_EFFECTS) v[36] = phase.departing;
                    else if (!old_layer) {
                        if (gpu_scene_animated_art(v[33]) || v[33] == 8.f) v[36] = phase.current;
                        if (v[33] == 1.f && phase.water_valid) v[34] = phase.water;
                    }
                    x = v + 19;
                    y = v + 20;
                    w = v + 21;
                    z = v + 23;
                } else {
                    Vert *v = (Vert *)dst;
                    if (!old_layer && v->a >= 2.f && phase.flash_pair) {
                        const float previous = s_last_scene.flash[v->g > 0.f];
                        if (floorf(previous) == floorf(v->a)) v->a = previous + alpha * (v->a - previous);
                    }
                    x = &v->visual_x;
                    y = &v->visual_y;
                    w = &v->visual_w;
                    z = &v->visual_z;
                }
                if (near_face) {
                    *x = near_points[j].x;
                    *y = near_points[j].y;
                    *w = near_points[j].w;
                    *z = *w - 16.f;
                } else if (move && *w > 0.0f) {
                    /* A recovered corner may be welded to the new mesh, whose depth is the reference for its weight. */
                    const float ratio = old_layer && faces[f].depth[j] > 0.f
                        ? gpu_temporal_lerp_depth(&to[f], &placed, j) / faces[f].depth[j]
                        : placed.w[j] != 0.f ? placed.w[j]
                        : faces[f].q[j] > 0.f && placed.q[j] > 0.f ? faces[f].q[j] / placed.q[j] : 1.f;
                    if (ratio > 0.0001f && isfinite(ratio)) {
                        const float clip_near = *w - *z;
                        *w *= ratio;
                        *x = placed.x[j] * (*w);
                        *y = placed.y[j] * (*w);
                        if (*z != 0.0f)
                            *z = *w - clip_near;
                        if ((affine_uv || perspective_uv) && *w > 1.0e-5f && isfinite(*w)) {
                            /* The lens must start with the picture weight while Z/W stays physical. */
                            const float uv_w = perspective_uv ? 1.f / uv_q[j] : 1.f;
                            *x = placed.x[j] * uv_w;
                            *y = placed.y[j] * uv_w;
                            *z = (*z / *w) * uv_w;
                            float *texture = ((TexVert *)dst)->v;
                            const float scale = uv_w / *w;
                            /* Smooth clip distances use the same homogeneous scale as the position. */
                            texture[25] *= scale;
                            texture[26] *= scale;
                            *w = uv_w;
                            texture[22] = 1.f;
                        }
                    }
                }
                if (faces[f].world)
                    rotate_scene_pitch(view->focal_y, center_x, view->horizon, 120.f,
                                        view->pitch_sin, view->pitch_cos, x, y, w, z);
                *used += stride;
                ++count;
            }
        }
        if (!count)
            continue;
        span_offsets[groups] = count;
        VkProjectedRange stream_range = {storage->buffer, offset, (const unsigned char *)storage->map + offset, count};
        VkProjectedRange projected = stream_range;
        const int combined = groups > 1 && !cmd->retail && project_vertices(&s_projected_replay[s_frame_idx % VK_FRAMES],
            stream_range.vertices, count, cmd->textured, center_x, 120.f, 1, &s_now_scene.camera, &projected);
        if (combined) {
            if (!projected.count) continue;
            if (layer == CURRENT_SCENE && (cb ? can_join_world_ranges(projected.vertices, projected.count) :
                s_ms_count == VK_SAMPLE_COUNT_1_BIT && effects_depth() &&
                world_ranges_depth_valid(projected.vertices, projected.count))) {
                replay_current_range(cb, s, cmd, old_layer, projected, NULL);
                continue;
            }
            stream_range = projected;
        }
        for (int index = 0; index < groups; ++index) {
            const VkHistoryCommand *part = &cmds[group_first+index];
            const uint32_t first_input = span_offsets[index] / 3, limit_input = span_offsets[index + 1] / 3;
            const uint32_t first = combined ? s_projected_first[first_input] : span_offsets[index];
            const uint32_t limit = combined ? s_projected_first[limit_input] : span_offsets[index + 1];
            if (first == limit) continue;
            const size_t byte_offset = first * stride;
            VkProjectedRange range = {stream_range.buffer, stream_range.offset + byte_offset,
                (const unsigned char *)stream_range.vertices + byte_offset, limit-first};
            VkPriorReplayRange prior = {first_input, limit_input - first_input,
                combined ? s_projected_first + first_input : NULL};
            if (!combined && !part->retail) {
                const int remap = track_prior && !part->grown && range.count <= VK_TBUF_VERTS;
                const int placed = project_vertices(&s_projected_replay[s_frame_idx % VK_FRAMES],
                    range.vertices, range.count, part->textured, center_x, 120.f, remap, &s_now_scene.camera, &range);
                if (!range.count) continue;
                if (placed && remap) prior.projected_first = s_projected_first;
                else if (placed) prior.count = 0;
            }
            replay_current_range(cb, s, part, old_layer, range, track_prior ? &prior : NULL);
        }
    }
}
static void replay_sky(VkCommandBuffer cb, const VkRecordedScene *s, const VkRecordedScene *last, float alpha,
                       VkRect2D region) {
#ifdef PSX_HAS_GAME_HOST
    if (s->panorama) {
        VkSkyParams sky = s->sky;
        sky.frame[1] = 0;
        if (last->panorama == s->panorama && last->sky.area == sky.area) {
            const float dx = remainderf(s->sky.camera[3] - last->sky.camera[3], 1.0f);
            sky.camera[3] = last->sky.camera[3] + dx * alpha;
            const float p = atan2f(last->sky.camera[1], last->sky.camera[2]), q = atan2f(sky.camera[1], sky.camera[2]);
            sky.camera[1] = sinf(p + (q - p) * alpha);
            sky.camera[2] = cosf(p + (q - p) * alpha);
            for (int k = 0; k < 4; ++k) {
                sky.style[k] = last->sky.style[k] + (sky.style[k] - last->sky.style[k]) * alpha;
                sky.range[k] = last->sky.range[k] + (sky.range[k] - last->sky.range[k]) * alpha;
                if (k < 3)
                    sky.eye[k] = last->sky.eye[k] + (sky.eye[k] - last->sky.eye[k]) * alpha;
            }
            sky.basin = last->sky.basin + (sky.basin - last->sky.basin) * alpha;
            const uint32_t ticks = (uint32_t)sky.tick - (uint32_t)last->sky.tick;
            if (sky.tick >= 0 && last->sky.tick >= 0 && ticks <= PSX_FACTORY_SMOKE_CYCLE)
                sky.eye[3] = last->sky.eye[3] + alpha * ticks / PSX_FACTORY_SMOKE_CYCLE;
        }
        sky_draw(cb, 0, s->panorama, &sky, region,
                 s->sky_texture >= 0 ? s_recorded_textures[s->sky_texture].set : VK_NULL_HANDLE);
    }
#else
    (void)cb;
    (void)s;
    (void)last;
    (void)alpha;
    (void)region;
#endif
}
static int prior_masks_compatible(const VkRecordedScene *scene) {
    const VkHistoryCommand *commands = scene->commands.data;
    for (int i = 0; i < scene->nc; ++i)
        if (commands[i].check) return 0;
    return 1;
}

static VkPipeline prior_mark_pipeline(void) {
    const VkSampleCountFlagBits samples = s_ms_drawing ? s_ms_count : VK_SAMPLE_COUNT_1_BIT;
    if ((unsigned)samples >= sizeof s_mark_uncovered / sizeof *s_mark_uncovered || !pp_init_device_objects())
        return VK_NULL_HANDLE;
    VkPipeline *cached = &s_mark_uncovered[samples];
    if (!*cached) {
        const VkPipelineColorBlendAttachmentState no_color = {0};
        VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = depth.stencilTestEnable = VK_TRUE;
        depth.depthCompareOp = VK_COMPARE_OP_EQUAL;
        depth.front = (VkStencilOpState){.failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_REPLACE,
            .depthFailOp = VK_STENCIL_OP_KEEP, .compareOp = VK_COMPARE_OP_ALWAYS, .compareMask = 0,
            .writeMask = VK_PRIOR_DEPTH_STENCIL_BIT, .reference = VK_PRIOR_DEPTH_STENCIL_BIT};
        depth.back = depth.front;
        *cached = screen_pipeline_state(s_pp_vs, VK_NULL_HANDLE, s_pp_pl, s_ms_drawing ? s_ms_pass : s_world_pass,
                                        samples, &depth, 1, &no_color, NULL);
    }
    return *cached;
}

/* Do not change the initial draw until all passes needed by this history are available. */
static VkPipeline prepare_prior_layers(void) {
    if (!s_world_depth_on || !effects_depth() || !prior_masks_compatible(&s_now_scene) ||
        !prior_masks_compatible(&s_last_scene)) return VK_NULL_HANDLE;
    VkPipeline mark = prior_mark_pipeline();
    if (!mark) return VK_NULL_HANDLE;
    enum { PRIOR_FLAT = 1, PRIOR_TEXTURE = 2, PRIOR_NEAREST = 4 };
    unsigned programs = 0, covered = 0;
    const VkHistoryCommand *commands = s_last_scene.commands.data;
    const GpuTemporalTriangle *faces = s_last_scene.triangles.data;
    const int *gone = s_gone_buf.data;
    for (int c = 0; c < s_last_scene.nc; ++c) {
        const VkHistoryCommand *cmd = &commands[c];
        if (cmd->semi >= 0 || cmd->grown) continue;
        const unsigned kind = !cmd->textured ? PRIOR_FLAT : cmd->nearest ? PRIOR_NEAREST : PRIOR_TEXTURE;
        if ((covered & kind) && !cmd->held && !cmd->retail) continue;
        for (int f = cmd->first; f < cmd->first + cmd->count; ++f) {
            if (!gone[f] || !faces[f].world || faces[f].sprite || faces[f].q[0] < 0) continue;
            if (cmd->held || cmd->retail) return VK_NULL_HANDLE;
            programs |= kind;
            if (faces[f].modelled && gone[f] == 1) {
                covered |= kind;
                break;
            }
        }
    }
    for (unsigned kind = PRIOR_FLAT; kind <= PRIOR_NEAREST; kind <<= 1) {
        const int texture = kind != PRIOR_FLAT;
        const int start = kind == PRIOR_NEAREST ? PIPE_NEAREST : 0;
        if ((programs & kind) &&
            (!get_pipeline(start + texture, 0, 0, VK_PRIOR_COLOR_STENCIL, 0) ||
             !get_pipeline(start + (texture ? 8 : 0), 0, 0, VK_RESTORE_PRIOR_STENCIL, 1))) return VK_NULL_HANDLE;
        if ((covered & kind) && !get_pipeline(start + (texture ? 8 : 0), 0, 0, VK_COVERED_PRIOR_STENCIL, 0))
            return VK_NULL_HANDLE;
    }
    return programs ? mark : VK_NULL_HANDLE;
}

static void bind_prior_depth(VkCommandBuffer cb, const VkPriorDepthDraw *draw, int covered) {
    p_vkCmdSetScissor(cb, 0, 1, &draw->clip);
    p_vkCmdBindVertexBuffers(cb, 0, 1, &draw->buffer, &draw->offset);
    const int stencil = covered ? VK_COVERED_PRIOR_STENCIL : VK_RESTORE_PRIOR_STENCIL;
    const int program = draw->texture ? texture_program(&draw->push.textured, 8) : 0;
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, get_pipeline(program, 0, 0, stencil, !covered));
    p_vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, covered ? 0 : VK_PRIOR_DEPTH_STENCIL_BIT);
    if (draw->texture) {
        TexPush push = draw->push.textured;
        push.grown[3] = covered ? 0 : -2;
        push.semipass = 0;
        push.semi = -1;
        p_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pl_tex, 0, 1, &draw->texture, 0, NULL);
        p_vkCmdPushConstants(cb, s_pl_tex, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    } else
        p_vkCmdPushConstants(cb, s_pl_geo, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof draw->push.flat, &draw->push.flat);
}

static void prior_restore_depth(VkCommandBuffer cb, VkPipeline mark, VkRect2D region, const VkViewport *world_view) {
    /* The clear value marks pixels where the current frame did not write any depth. */
    const VkViewport screen = {0, 0, (float)region.extent.width, (float)region.extent.height, 1.f, 1.f};
    p_vkCmdSetViewport(cb, 0, 1, &screen);
    p_vkCmdSetScissor(cb, 0, 1, &region);
    p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, mark);
    p_vkCmdDraw(cb, 3, 1, 0, 0);
    p_vkCmdSetViewport(cb, 0, 1, world_view);
    for (unsigned i = 0; i < s_prior_depth_count; ++i) {
        const VkPriorDepthDraw *draw = &s_prior_depth[i];
        bind_prior_depth(cb, draw, 0);
        p_vkCmdDraw(cb, draw->count, 1, 0, 0);
    }
    if (!s_prior_covered_count) return;
    /* A transformed Z produces 1 - (1 - z) / clearance in the Vulkan viewport. */
    VkViewport covered_view = *world_view;
    covered_view.minDepth = 1.f - 1.f / 1.03f;
    p_vkCmdSetViewport(cb, 0, 1, &covered_view);
    for (unsigned i = 0; i < s_prior_depth_count; ++i) {
        const VkPriorDepthDraw *draw = &s_prior_depth[i];
        if (!draw->covered_count) continue;
        bind_prior_depth(cb, draw, 1);
        for (unsigned j = draw->covered_first; j - draw->covered_first < draw->covered_count; ++j) {
            const VkPriorSpan span = s_prior_covered[j];
            p_vkCmdDraw(cb, span.count, 1, span.first, 0);
        }
    }
}

static int recover_previous_effects(void) {
    if (!s_motion_stats.departed_faces || !s_last_scene.has_effects) return 0;
    const VkHistoryCommand *commands = s_now_scene.commands.data;
    for (int index = s_now_scene.world_end; index < s_now_scene.nc; ++index)
        if (commands[index].check) return 0;
    return 1;
}

static PsxViewRotation replay_phase_view(float alpha) {
    const PsxViewRotation before_view = s_last_scene.view, native_view = s_now_scene.view;
    const int paired = s_last_scene.camera.mode == s_now_scene.camera.mode;
    const float horizon = gpu_scene_horizon(paired, before_view.horizon, native_view.horizon, alpha);
    const float center_x = paired ? before_view.center_x + alpha * (native_view.center_x - before_view.center_x)
                                  : native_view.center_x;
    return psx_view_rotation(0, 0, center_x, horizon, native_view.focal_x, native_view.focal_y);
}

/* No Vulkan commands or new device allocations are made before the WSI slot is acquired. */
static void prepare_current_ranges(float alpha, uint64_t cutoff) {
    s_prepared_current.ready = 0;
    const uint64_t began = SDL_GetPerformanceCounter();
    const uint64_t estimate = s_prepared_current.estimate ? s_prepared_current.estimate : SDL_GetPerformanceFrequency() / 750;
    if (began >= cutoff || estimate >= cutoff - began) return;
    const uint32_t slot = s_frame_idx % VK_FRAMES;
    VkReplayBuffer *storage = &s_replay_buffers[slot];
    const size_t needed = (size_t)(s_now_scene.nt + s_last_scene.nt) * 3 * sizeof(VkHistoryVertex);
    if (storage->room < needed || p_vkGetFenceStatus(s_dev, s_fence[slot]) != VK_SUCCESS) return;
    if (!s_projected_replay[slot]) return;
    s_prepared_current.cutoff = cutoff;
    s_prepared_current.count = 0;
    s_prepared_current.boundary[0] = 0;
    projection_reset(s_projected_replay[slot]);
    s_projection_prepare_failed = 0;
    s_projection_no_alloc = 1;
    const int sky_end = s_motion_stats.departed_faces ? s_now_scene.first_world_command : 0;
    const int world_end = recover_previous_effects() ? s_now_scene.world_end : sky_end;
    const int limits[] = {0, sky_end, world_end, s_now_scene.nc};
    const PsxViewRotation view = replay_phase_view(alpha);
    size_t written = 0;
    for (int segment = 0; segment < 3 && !s_projection_prepare_failed; ++segment) {
        replay_layer(VK_NULL_HANDLE, storage, &written, &s_now_scene, alpha, &view, CURRENT_SCENE,
                     limits[segment], limits[segment+1], 0);
        s_prepared_current.boundary[segment+1] = s_prepared_current.count;
    }
    s_projection_no_alloc = 0;
    if (s_projection_prepare_failed) return;
    const uint64_t duration = SDL_GetPerformanceCounter() - began;
    s_prepared_current.estimate = (s_prepared_current.estimate ? 3 * s_prepared_current.estimate + duration : 4 * duration) / 4;
    s_prepared_current.bracket = s_bracket;
    s_prepared_current.alpha = alpha;
    s_prepared_current.slot = slot;
    s_prepared_current.bytes = written;
    s_prepared_current.ready = 1;
}

static void draw_current_ranges(VkCommandBuffer cb, VkReplayBuffer *storage, size_t *written, float alpha,
                                const PsxViewRotation *view, int first, int last, int segment, int prepared) {
    if (!prepared) {
        replay_layer(cb, storage, written, &s_now_scene, alpha, view, CURRENT_SCENE, first, last, 0);
        return;
    }
    for (int index = s_prepared_current.boundary[segment]; index < s_prepared_current.boundary[segment+1]; ++index) {
        const VkPreparedDraw *draw = &s_prepared_current.draw[index];
        replay_draw_range(cb, &s_now_scene, draw->command, 0, draw->range, NULL);
    }
}

static void replay_scene_layers(VkCommandBuffer cb, VkReplayBuffer *storage, float alpha, int prepared,
                                VkRect2D region, const VkViewport *viewport) {
    const PsxViewRotation phase_view = replay_phase_view(alpha);
    size_t written = prepared ? s_prepared_current.bytes : 0;
    int first = 0;
    VkPipeline mark_prior = VK_NULL_HANDLE;
    s_prior_depth_count = s_prior_covered_count = 0;
    if (s_motion_stats.departed_faces) {
        /* Sky tiles overwrite colour but leave depth intact. Draw them before any recovered faces. */
        first = s_now_scene.first_world_command;
        draw_current_ranges(cb, storage, &written, alpha, &phase_view, 0, first, 0, prepared);
        mark_prior = prepare_prior_layers();
        replay_layer(cb, storage, &written, &s_last_scene, alpha, &phase_view, PREVIOUS_SURFACES, 0, s_last_scene.nc,
                     mark_prior != VK_NULL_HANDLE);
    }
    if (recover_previous_effects()) {
        /* Finish a disappearing flash against the current depth, before the HUD. */
        draw_current_ranges(cb, storage, &written, alpha, &phase_view, first, s_now_scene.world_end, 1, prepared);
        replay_layer(cb, storage, &written, &s_last_scene, alpha, &phase_view, PREVIOUS_EFFECTS, 0, s_last_scene.nc, 0);
        first = s_now_scene.world_end;
    }
    draw_current_ranges(cb, storage, &written, alpha, &phase_view, first, s_now_scene.nc, 2, prepared);
    if (s_prior_depth_count) prior_restore_depth(cb, mark_prior, region, viewport);
}

static int show_between(float alpha, int optional, int linear) {
    if (optional && !present_retire(0)) return 0;
    if (between_recording() && !use_geometry() && alpha > 0 && alpha < 1 && color_available()) {
        if (!color_resources())
            return 0;
        ui_prepare_frame(s_color_top, s_color_surface < 0 && s_menu_pin, 1);
        flush_work();
        VkImage swap;
        VkCommandBuffer cb;
        uint32_t index, frame;
        if (!acquire_frame(optional, 1, &swap, &cb, &index, &frame))
            return 0;
        int shown = color_present(cb, swap, index, frame, s_color_surface, s_color_top, s_color_height, linear, alpha);
        if (shown)
            return shown == 1;
        if (s_color_surface < 0)
            compose_vram(cb,swap,index,frame,s_menu_x,s_color_top,s_menu_width,s_color_height,linear,s_menu_pin);
        else
            compose_wide(cb,swap,index,frame,s_color_surface,s_color_top,s_color_height,linear);
        return 0;
    }
    if (!use_geometry() || !(alpha > 0 && alpha < 1) || !between_recording() || !match_bracket() || s_now_scene.width != s_wide_w)
        return 0;
    const int i = wide_surf_for(VK_INTERMEDIATE_BASE);
    if (i < 0)
        return 0;
    const uint32_t slot = s_frame_idx % VK_FRAMES;
    if (optional && p_vkGetFenceStatus(s_dev, s_fence[slot]) != VK_SUCCESS)
        return 0;
    if (!optional)
        vk_require(p_vkWaitForFences(s_dev, 1, &s_fence[slot], VK_TRUE, UINT64_MAX), "intermediate vertex buffer");
    VkReplayBuffer *storage = &s_replay_buffers[slot];
    const size_t need = (size_t)(s_last_scene.nt + s_now_scene.nt) * 3 * sizeof(VkHistoryVertex);
    if (!replay_buffer(storage, need))
        return 0;
    const int prepared = s_prepared_current.ready && s_prepared_current.bracket == s_bracket &&
        s_prepared_current.slot == slot && s_prepared_current.alpha == alpha;
    s_prepared_current.ready = 0;
    ui_prepare_frame(s_now_scene.top, 0, 1);
    flush_work();
    VkImage sc;
    VkCommandBuffer cb;
    uint32_t idx, fr;
    if (!acquire_frame(optional, 1, &sc, &cb, &idx, &fr))
        return 0;
    if (!prepared) projection_reset(s_projected_replay[fr]);
    s_between_drawing = 1;
    s_extra_alpha = alpha;
#ifdef PSX_HAS_GAME_HOST
    s_weather.replay_used = 0;
    s_weather.replay = s_now_scene.atmosphere;
    s_weather.replay.frame[1] = 0;
    const VkAtmosphere *previous = &s_last_scene.atmosphere;
    if (previous->deck[3] && s_weather.replay.deck[3]) {
        for (int axis = 0; axis < 3; ++axis)
            s_weather.replay.deck[axis] += (1-alpha)*(previous->deck[axis]-s_weather.replay.deck[axis]);
    }
    if (s_weather.replay.motion[1] && previous->motion[1] == s_weather.replay.motion[1]) {
        float change = s_weather.replay.motion[0] - previous->motion[0];
        if (change < -.5f) change += 1.f;
        if (fabsf(change) < .1f) s_weather.replay.motion[0] = previous->motion[0] + alpha * change;
        const float horizon = previous->frame[2] + alpha * (s_weather.replay.frame[2] - previous->frame[2]);
        const PsxViewRotation view = psx_view_rotation(0,0,s_view.center_x,horizon,s_view.focal_x,s_view.focal_y);
        s_weather.replay.frame[2] = horizon;
        s_weather.replay.lens[0] = view.pitch_sin;
        s_weather.replay.lens[1] = view.pitch_cos;
        const float turn = atan2f(previous->focal[3], previous->focal[2]);
        const float angle = turn + alpha * remainderf(atan2f(s_weather.replay.focal[3],s_weather.replay.focal[2])-turn,6.28318530718f);
        s_weather.replay.focal[2] = cosf(angle);
        s_weather.replay.focal[3] = sinf(angle);
    }
#endif
    const int h = s_now_scene.height;
    wide_pass_for(cb, i, 0, h - 1);
    VkRect2D region = {{0, 0}, {(uint32_t)(s_wide_w * s_scale), (uint32_t)(h * s_scale)}};
    VkClearAttachment clear[2] = {0};
    const uint16_t color = s_now_scene.clear;
    clear[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    for (int j = 0; j < 3; ++j)
        clear[0].clearValue.color.float32[j] = ((color >> (j * 5)) & 31) / 31.0f;
    clear[0].clearValue.color.float32[3] = (color >> 15) & 1;
    clear[1].aspectMask = DS_ASPECT;
    clear[1].clearValue.depthStencil = (VkClearDepthStencilValue){1.0f, (uint32_t)(color >> 15)};
    VkClearRect cr = {region, 0, 1};
    p_vkCmdClearAttachments(cb, 2, clear, 1, &cr);
    replay_sky(cb, &s_now_scene, &s_last_scene, alpha, region);
    VkViewport vp = {0, 0, (float)(s_wide_w * s_scale), (float)(VRAM_H * s_scale), 0, 1};
    p_vkCmdSetViewport(cb, 0, 1, &vp);
    replay_scene_layers(cb, storage, alpha, prepared, region, &vp);
    p_vkCmdEndRenderPass(cb);
    ms_resolve_in(cb, i);
    s_between_source_y = s_now_scene.top;
    s_surface_clear[i] = s_now_scene.clear;
    PsxCameraPresentBand camera = s_now_scene.camera;
    if (camera.valid && s_last_scene.camera.valid) {
        camera.horizon = gpu_scene_horizon(camera.mode == s_last_scene.camera.mode,
                                           s_last_scene.camera.horizon,camera.horizon,alpha);
        camera.teleport_warp |= s_last_scene.camera.teleport_warp;
    }
    camera.top = 0;
    psx_camera_present_store(s_present_bands[i],camera);
    const int shown = compose_wide(cb, sc, idx, fr, i, 0, h, linear);
    s_between_drawing = 0;
    s_extra_alpha = 1.0f;
    return shown;
}
int vk_renderer_set_interpolation(int enabled, double refresh, int requested, int mode) {
    vkrt_barrier();
    if (enabled && (!s_present_fences || !s_live_extra_mode)) return 0;
    return vk_renderer_configure_interpolation(enabled,refresh,requested,mode);
}
int vk_renderer_configure_interpolation(int enabled, double refresh, int requested, int mode) {
    vkrt_barrier();
#ifdef PSX_DISABLE_FRAME_INTERPOLATION
    (void)refresh;
    (void)requested;
    (void)mode;
    return enabled ? 0 : 1;
#else
    if (mode < 0 || mode > 2) return 0;
    const double fps = requested > 0 ? requested : refresh;
    if (enabled && (!s_ctx_ok || (mode == 2 && !s_geometry_corrected) || !isfinite(fps) || fps < 30 || fps > 1000))
        return 0;
    if (s_between_on != (enabled != 0) || s_between_mode != mode)
        between_invalidate();
    if (!enabled && s_vk_script.pictures) {
        free(s_vk_script.pictures);
        s_vk_script.pictures = NULL;
        s_between_scripted = 0;
    }
    s_between_on = enabled != 0;
    s_between_rate = (unsigned)(isfinite(fps) && fps > 0 && fps <= 1000 ? lround(fps) : 60);
    s_between_mode = mode;
    return 1;
#endif
}
int vk_renderer_records_geometry(void) {
 return between_recording() && use_geometry(); }
int vk_renderer_interpolation_enabled(void) {
    return between_recording();
}
void vk_renderer_interpolation_stats(uint64_t out[6]) {
    vkrt_barrier();
    out[0] = s_base_count;
    out[1] = s_extra_count;
    out[2] = (uint64_t)s_now_scene.nt;
    out[3] = (uint64_t)s_motion_stats.camera_inliers;
    out[4] = (uint64_t)s_pair_moving;
    out[5] = s_skipped_extra;
}
int vk_renderer_shown_script(const PsxShownPicture *pictures, int count, uint64_t first, uint64_t period) {
    vkrt_barrier();
    if (!s_ctx_ok || !s_between_on || !pictures || count <= 0 || !period)
        return 0;
    PsxShownPicture *copy = malloc((size_t)count * sizeof *copy);
    if (!copy)
        return 0;
    memcpy(copy, pictures, (size_t)count * sizeof *copy);
    free(s_vk_script.pictures);
    s_between_scripted = 1;
    s_vk_script = (PsxShownScript){.pictures = copy, .count = (uint32_t)count, .first = first, .period = period};
    return 1;
}
void vk_renderer_shown_counts(unsigned *shown, unsigned *missed, unsigned *late, unsigned *timeouts, unsigned *left) {
    vkrt_barrier();
    if (shown)
        *shown = s_vk_script.shown;
    if (missed)
        *missed = s_vk_script.missed;
    if (late)
        *late = s_vk_script.late;
    if (timeouts)
        *timeouts = s_vk_script.timeouts;
    if (left)
        *left = s_vk_script.count - s_vk_script.next;
}
static void finish_script(void) {
    if (s_vk_script.next == s_vk_script.count) {
        free(s_vk_script.pictures);
        s_vk_script.pictures = NULL;
        s_between_scripted = 0;
    }
}
static void script_vram_presented(void) {
    const uint32_t frame = psx_shown_frame_of(s_vk_cycle, s_vk_script.first, s_vk_script.period);
    if (psx_shown_script_native_presented(&s_vk_script, frame)) finish_script();
}
static int play_script(int surface, int y, int h, int linear) {
    if (!s_vk_script.pictures || !s_between_scripted)
        return 0;
    const uint32_t frame = psx_shown_frame_of(s_vk_cycle, s_vk_script.first, s_vk_script.period);
    float alpha = 1.0f;
    while (psx_shown_script_step(
               &s_vk_script, frame, psx_shown_frame_of(s_vk_previous_cycle,s_vk_script.first,s_vk_script.period),
               (use_geometry() ? s_last_scene.active && s_now_scene.active : color_available()) ? 2 : 1,
               &alpha) == PSX_SHOWN_PRESENT) {
        int ok = 0;
        if (alpha < 1.0f) {
            if (use_geometry() ? match_bracket() : color_available())
                ok = show_between(alpha, 0, linear);
        } else {
            VkCommandBuffer cb;
            VkImage sc;
            uint32_t idx, fr;
            if (acquire_present(&sc, &cb, &idx, &fr)) {
                if (surface >= 0) ok = compose_wide(cb,sc,idx,fr,surface,y,h,linear);
                else {
                    const int result = color_present(cb,sc,idx,fr,-1,y,h,linear,1.f);
                    ok = result ? result > 0 : compose_vram(cb,sc,idx,fr,s_menu_x,y,s_menu_width,h,linear,s_menu_pin);
                }
            }
        }
        if (ok)
            psx_shown_script_presented(&s_vk_script);
        else
            psx_shown_script_missed(&s_vk_script);
    }
    finish_script();
    return 1;
}
void vk_renderer_before_pace(uint64_t deadline, double period_ms, uint64_t cycle, void (*wait_until)(uint64_t),
                             int allowed, int linear) {
    vkrt_barrier();
    s_native_target = 0;
    s_vk_cycle = cycle;
    const int menu = allowed >= PSX_VK_PACE_MENU && between_recording() &&
        (s_between_scripted || s_between_rate * period_ms > 1000.5);
    if (menu != s_menu_frame) {
        between_invalidate();
        s_menu_frame = menu;
    }
    if (menu) s_menu_serial = ++s_color_serial;
    if (!s_between_on || s_vk_script.pictures || !allowed || !wait_until || !deadline || !(period_ms > 0.0) ||
        !s_between_rate || !s_present_fences || !s_live_extra_mode)
        return;
    const uint64_t freq = SDL_GetPerformanceFrequency(), period = (uint64_t)(period_ms * (double)freq / 1000.0);
    const uint64_t step = freq / s_between_rate;
    if (deadline < period || !step)
        return;
    uint64_t now = SDL_GetPerformanceCounter();
    /* A stall longer than the optional slot otherwise prevents the next cost sample forever. */
    if (s_extra_cost && now >= s_cost_sample && now - s_cost_sample >= freq)
        s_extra_cost = 0;
    const uint64_t guard = SDL_max(freq / 2000, s_extra_cost + freq / 2000);
    GpuDisplayInfo di;
    gpu_get_display_info(&di);
    if (di.depth24 || di.disabled || !di.width || !di.height)
        return;
    const int wide = !menu || allowed == PSX_VK_PACE_MENU_WIDE || allowed == PSX_VK_PACE_MENU_WIDE_43;
    const int surface = wide ? displayed_surface((int)di.display_x) : -1;
    if (surface < 0 && !menu) return;
    const int pin = surface < 0 && (allowed == PSX_VK_PACE_MENU_43 || allowed == PSX_VK_PACE_MENU_WIDE_43);
    /* Pace the native swap on the worker, leaving the CPU free to build the next pair. */
    uint64_t phase = 0;
#if defined(PSX_SDL3) && defined(VK_EXT_swapchain_maintenance1)
    if (s_presenter.thread && !s_vk_shown_log.on && step < period - period / 32) {
        phase = SDL_min(step * 7 / 8, freq * 7 / 1000);
        s_native_target = deadline + phase;
    }
#endif
    const uint64_t cutoff = deadline + phase - SDL_min(phase, freq / 500);
    if (now >= cutoff || now < s_costly_until) return;
    if (!phase && !present_retire(0)) return;
    if (menu) flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    int ready;
    if (menu) {
        menu_native(surface < 0 ? MENU_VRAM : MENU_WIDE,surface,(int)di.display_x,(int)di.display_y,
                    surface < 0 ? (int)di.width : s_wide_w,(int)di.height,pin);
        ready = color_available();
    } else if (use_geometry()) {
        const uint64_t prior = s_bracket;
        ready = seal_scene(surface, (int)di.display_y, (int)di.height);
        if (s_bracket == prior)
            return;
    } else {
        const uint64_t prior = s_color_pending;
        ready = color_native(surface, (int)di.display_y, (int)di.height);
        if (s_color_pending == prior)
            return;
    }
    uint64_t span = period;
    if (s_last_native_deadline && deadline > s_last_native_deadline && deadline - s_last_native_deadline <= 4 * period)
        span = deadline - s_last_native_deadline;
    /* The bracket has advanced even when a busy page rules out its optional frame. */
    s_last_native_deadline = deadline;
    if (use_geometry()) {
        /* The native image can render while the CPU matches the pair and waits for its display slot. */
        VkWorkPage *next = &s_work_pages[(s_work_index + 1u) % VK_WORK_PAGES];
        if (!s_work_cb || s_vcount || s_tcount ||
            (next->submitted && p_vkGetFenceStatus(s_dev, next->done) != VK_SUCCESS))
            return;
        ms_resolve(surface);
        finish_native_work();
    }
    if (!ready || span > deadline || step >= span - span / 32)
        return;

    /* Quantize phases inside a bracket so 59.94 Hz never generates a redundant 0.999 endpoint at 120 FPS. */
    /* Match while the preceding swap is in flight. Its result is needed only for cadence. */
    if (phase && use_geometry() && !match_bracket()) return;
    if (phase && !present_retire(1)) return;
    const uint64_t bracket = s_base_count;
    float alpha = psx_live_presentation_sample(&s_cadence, bracket, span, step, 1);
    const uint64_t start = deadline - span;
    int prepared = phase && use_geometry();
    while (alpha < 1.f) {
        const uint64_t target = start + phase + (uint64_t)(span * (double)alpha);
        now = SDL_GetPerformanceCounter();
        if (now >= cutoff || cutoff - now <= guard) break;
        if (target > start && now < target + step / 4) {
            if (!prepared) {
                if (use_geometry()) {
                    if (!match_bracket()) break;
                } else if (surface >= 0) ms_resolve(surface);
                prepared = 1;
            }
            const uint64_t lead = phase ? step - step / 8 : psx_live_presentation_lead(step, guard, step / 8);
            if (target > lead && SDL_GetPerformanceCounter() < target - lead) {
                if (use_geometry()) prepare_current_ranges(alpha, target - lead);
                wait_until(target - lead);
            }
            if (phase && alpha > 1.f / s_cadence.slots && !present_retire(1)) break;
            const uint64_t began = SDL_GetPerformanceCounter();
            if (began >= cutoff || cutoff - began <= guard || began >= target + step / 4) break;
            s_extra_target = target;
            s_extra_deadline = SDL_min(cutoff - freq / 2000, target + step / 3);
            s_extra_slept = 0;
            s_extra_wait = wait_until;
            const int shown = show_between(alpha, 1, linear);
            s_extra_wait = NULL;
            s_cost_sample = SDL_GetPerformanceCounter();
            const uint64_t elapsed = s_cost_sample - began - s_extra_slept;
            s_extra_cost = s_extra_cost ? (s_extra_cost * 3 + elapsed) / 4 : elapsed;
            if (!shown) ++s_skipped_extra;
            if (elapsed >= period) { s_costly_until = s_cost_sample + period; s_extra_cost = 0; break; }
            if (!shown) break;
        } else ++s_skipped_extra;
        alpha = psx_live_presentation_sample(&s_cadence, bracket, span, step, 1);
    }
}
