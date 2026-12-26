typedef struct {
    GpuTemporalBuffer buffer;
    size_t count, remaining, first, end;
    uint32_t table;
    int top, surface, base;
    PsxViewBounds bounds;
} VkViewFacePage;
static VkViewFacePage s_view_pages[2], *s_view_writer;
int vk_renderer_pending_view_links;
void vk_renderer_begin_view_faces(int top, int game) {
    vkrt_barrier();
    s_view_writer = NULL;
    if (top < 0 || top > VRAM_H - 240) {
        for (int i = 0; i < 2; ++i)
            s_view_pages[i].count = s_view_pages[i].remaining = 0;
        vk_renderer_pending_view_links = 0;
        return;
    }
    VkViewFacePage *p = &s_view_pages[top >= 240];
    p->top = top;
    p->count = p->remaining = p->first = p->end = 0;
    vk_renderer_pending_view_links = s_view_pages[0].remaining != 0 || s_view_pages[1].remaining != 0;
    if (game && s_ctx_ok && s_geometry_corrected && s_view.active) {
        PsxViewBounds visible = {-s_wide_offset, 0, s_wide_w > 0 ? s_wide_w - s_wide_offset - 1 : 319, 239};
        p->bounds = psx_view_source_bounds(&s_view, 0, 0, visible);
        s_view_writer = p;
    }
}
int vk_renderer_collecting_view_faces(void) {
    return s_view_writer != NULL;
}
int vk_renderer_view_bounds_intersect(const uint32_t screen[4]) {
    vkrt_barrier();
    if (!s_view_writer)
        return 0;
    const PsxViewBounds b = s_view_writer->bounds;
    unsigned common = 15;
    for (int i = 0; i < 4; ++i) {
        int x = (int16_t)screen[i], y = (int16_t)(screen[i] >> 16);
        if (x == -1024 || x == 1023 || y == -1024 || y == 1023)
            return 1;
        common &= (x < b.left - 1) | ((x > b.right + 1) << 1) | ((y < b.top - 1) << 2) | ((y > b.bottom + 1) << 3);
    }
    return common == 0;
}
void vk_renderer_stage_view_quad(const PsxViewQuad *face) {
    vkrt_barrier();
    if (!s_view_writer || !face || !psx_view_opaque_quad(face->command))
        return;
    const float left = -(float)s_wide_offset - 1, right = (float)(s_wide_w - s_wide_offset) + 1;
    unsigned common = 15;
    for (int i = 0; i < 4; ++i) {
        const PsxVkViewCorner *c = &face->corner[i];
        if (!isfinite(c->x + c->y + c->depth) || !(c->depth > 0))
            return;
        PsxViewPoint p = psx_view_rotate(&s_view, c->x, c->y, 0, 0);
        unsigned flags =
            (p.x < left * p.w) | ((p.x > right * p.w) << 1) | ((p.y < -p.w) << 2) | ((p.y > 241 * p.w) << 3);
        common &= flags;
    }
    if (common)
        return;
    size_t index = s_view_writer->count;
    if (index >= SIZE_MAX / sizeof(*face) - 1)
        return;
    PsxViewQuad *items = gpu_temporal_reserve(&s_view_writer->buffer, (index + 1) * sizeof(*face));
    if (items) {
        items[index] = *face;
        items[index].sequence = index;
        ++s_view_writer->count;
    }
}
static int view_quad_order(const void *left, const void *right) {
    const PsxViewQuad *a = left, *b = right;
    if (a->order != b->order)
        return a->order > b->order ? -1 : 1;
    return a->sequence == b->sequence ? 0 : a->sequence > b->sequence ? -1 : 1;
}
static void view_faces_shutdown(void) {
    for (int i = 0; i < 2; ++i) {
        free(s_view_pages[i].buffer.data);
        s_view_pages[i] = (VkViewFacePage){0};
    }
    s_view_writer = NULL;
    vk_renderer_pending_view_links = 0;
}
static void draw_view_face_range(int surface, int base, int top, const PsxViewQuad *items, size_t count) {
    flush_tex_batch();
    flush_geometry();
    enum { height = 240 };
    const int before_i = s_wide_cur, before_base = s_wide_cur_base, ox = s_off_x, oy = s_off_y,
              area[] = {s_da_x1, s_da_y1, s_da_x2, s_da_y2};
    const int prev[] = {s_world,       s_pc_valid, s_pq_valid,  s_unpinned, s_near_set,  s_band_active,
                        s_band_target, s_band_low, s_band_high, s_mask_set, s_mask_check};
    const int texture_window[] = {s_tw_mask_x, s_tw_mask_y, s_tw_off_x, s_tw_off_y};
    float px[3], py[3], q[3], depth[3], surface_z[3];
    uint64_t identities[3];
    memcpy(px, s_pc_x, sizeof px);
    memcpy(py, s_pc_y, sizeof py);
    memcpy(q, s_pq, sizeof q);
    memcpy(depth, s_depths, sizeof depth);
    memcpy(surface_z, s_surface_depths, sizeof surface_z);
    memcpy(identities, s_corner_ids, sizeof identities);
    const uint64_t anchor = s_world_anchor;
    s_world_anchor = 0;
    s_wide_cur = surface;
    s_wide_cur_base = s_off_x = base;
    s_off_y = top;
    s_da_x1 = base;
    s_da_x2 = base + 319;
    s_da_y1 = top;
    s_da_y2 = top + height - 1;
    s_world = s_pc_valid = s_pq_valid = s_band_active = 1;
    s_unpinned = s_near_set = s_mask_set = s_mask_check = 0;
    s_tw_mask_x = s_tw_mask_y = s_tw_off_x = s_tw_off_y = 0;
    s_band_target = GR_COLUMN_MIRROR_ONLY;
    const int faces[2][3] = {{0, 1, 3}, {3, 1, 2}};
    for (size_t n = 0; n < count; ++n) {
        const PsxViewQuad *face = &items[n];
        s_band_low = base + face->left;
        s_band_high = base + face->right;
        for (int half = 0; half < 2; ++half) {
            int x[3], y[3], u[3], v[3];
            float color[9];
            for (int j = 0; j < 3; ++j) {
                const PsxVkViewCorner *c = &face->corner[faces[half][j]];
                s_pc_x[j] = base + c->x;
                s_pc_y[j] = top + c->y;
                x[j] = (int)floorf(s_pc_x[j]);
                y[j] = (int)floorf(s_pc_y[j]);
                s_depths[j] = s_surface_depths[j] = c->depth;
                s_pq[j] = 1.f / c->depth;
                s_corner_ids[j] = c->identity;
                u[j] = c->u;
                v[j] = c->v;
                for (int k = 0; k < 3; ++k)
                    color[3 * j + k] = ((c->rgb >> (8 * k)) & 255) / 255.f;
            }
            gpu_textured_triangle(x, y, u, v, color, face->page, (face->clut & 63) * 16, face->clut >> 6,
                                  face->command & 1u, -1, NULL);
        }
        ++s_recovered_faces;
    }
    flush_tex_batch();
    s_wide_cur = before_i;
    s_wide_cur_base = before_base;
    s_off_x = ox;
    s_off_y = oy;
    s_da_x1 = area[0];
    s_da_y1 = area[1];
    s_da_x2 = area[2];
    s_da_y2 = area[3];
    s_world = prev[0];
    s_pc_valid = prev[1];
    s_pq_valid = prev[2];
    s_unpinned = prev[3];
    s_near_set = prev[4];
    s_band_active = prev[5];
    s_band_target = prev[6];
    s_band_low = prev[7];
    s_band_high = prev[8];
    s_mask_set = prev[9];
    s_mask_check = prev[10];
    s_tw_mask_x = texture_window[0];
    s_tw_mask_y = texture_window[1];
    s_tw_off_x = texture_window[2];
    s_tw_off_y = texture_window[3];
    memcpy(s_pc_x, px, sizeof px);
    memcpy(s_pc_y, py, sizeof py);
    memcpy(s_pq, q, sizeof q);
    memcpy(s_depths, depth, sizeof depth);
    memcpy(s_surface_depths, surface_z, sizeof surface_z);
    memcpy(s_corner_ids, identities, sizeof identities);
    s_world_anchor = anchor;
}

static int link_quad_order(const void *left, const void *right) {
    const PsxViewQuad *a = left, *b = right;
    if (a->bucket != b->bucket)
        return a->bucket < b->bucket ? -1 : 1;
    if (a->before != b->before)
        return a->before < b->before ? -1 : 1;
    return a->sequence == b->sequence ? 0 : a->sequence > b->sequence ? -1 : 1;
}
static size_t first_link(const PsxViewQuad *items, size_t first, size_t end, uint32_t key, int bucket) {
    while (first < end) {
        size_t mid = first + (end - first) / 2;
        uint32_t value = bucket ? items[mid].bucket : items[mid].before;
        if (value < key)
            first = mid + 1;
        else
            end = mid;
    }
    return first;
}
/* An OT insertion points at the previous head. Consecutive inserts sharing a head execute last-in first. */
void vk_renderer_visit_view_link(uint32_t address) {
    vkrt_barrier();
    address &= 0xffffffu;
    for (int i = 0; i < 2; ++i) {
        VkViewFacePage *p = &s_view_pages[i];
        if (!p->remaining)
            continue;
        PsxViewQuad *items = p->buffer.data;
        if (p->first < p->end) {
            size_t start = first_link(items, p->first, p->end, address, 0), end = start;
            while (end < p->end && items[end].before == address)
                ++end;
            if (end > start && items[start].sequence != SIZE_MAX) {
                if (s_wide_fb[p->surface] && s_wide_base[p->surface] == p->base)
                    draw_view_face_range(p->surface, p->base, p->top, items + start, end - start);
                items[start].sequence = SIZE_MAX;
                p->remaining -= end - start;
                if (!p->remaining)
                    p->count = p->first = p->end = 0;
            }
            if (address >= p->table && address - p->table < 512u * 4u && !(address & 3u))
                p->first = p->end = 0;
        }
        if (!p->remaining)
            continue;
        size_t first = first_link(items, 0, p->count, address, 1);
        if (first < p->count && items[first].bucket == address) {
            p->first = first;
            p->end = first + 1;
            while (p->end < p->count && items[p->end].bucket == address)
                ++p->end;
            p->table = address - 4u * (unsigned)items[first].order;
        }
    }
    vk_renderer_pending_view_links = s_view_pages[0].remaining != 0 || s_view_pages[1].remaining != 0;
}
static void draw_view_faces(int surface, int base, int top, int height) {
    VkViewFacePage *p = &s_view_pages[top >= 240];
    if (height != 240 || p->top != top || !p->count || p->remaining || !s_view.active || !s_geometry_corrected)
        return;
    if (s_view_writer == p)
        s_view_writer = NULL;
    if (!s_world_depth_on) {
        PsxViewQuad *items = p->buffer.data;
        size_t kept = 0;
        for (size_t i = 0; i < p->count; ++i)
            if (items[i].before < 0xffffffu && items[i].bucket < 0xffffffu)
                items[kept++] = items[i];
        p->remaining = p->count = kept;
        p->first = p->end = 0;
        p->surface = surface;
        p->base = base;
        if (kept > 1)
            qsort(items, kept, sizeof(*items), link_quad_order);
        vk_renderer_pending_view_links = s_view_pages[0].remaining != 0 || s_view_pages[1].remaining != 0;
        return;
    }
    if (p->count > 1)
        qsort(p->buffer.data, p->count, sizeof(PsxViewQuad), view_quad_order);
    draw_view_face_range(surface, base, top, p->buffer.data, p->count);
    p->count = 0;
}
static void retire_view_links(int base, int top) {
    VkViewFacePage *p = &s_view_pages[top >= 240];
    if (p->remaining && p->base == base && p->top == top) {
        p->remaining = p->count = p->first = p->end = 0;
        vk_renderer_pending_view_links = s_view_pages[0].remaining != 0 || s_view_pages[1].remaining != 0;
    }
}
