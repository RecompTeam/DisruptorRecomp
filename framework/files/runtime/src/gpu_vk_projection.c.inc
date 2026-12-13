/* Display-only vertices already include yaw and pitch. Keep the guest raster and temporal correspondences linear. */
struct VkProjectedChunk {
    VkBuffer buffer;
    VkDeviceMemory memory;
    unsigned char *map;
    size_t size, used;
    VkProjectedChunk *next;
};

typedef struct {
    VkBuffer buffer;
    VkDeviceSize offset;
    const void *vertices;
    uint32_t count;
} VkProjectedRange;

static GpuTemporalBuffer s_projection_scratch;
static VkProjectedChunk *s_projected_replay[VK_FRAMES];
static uint32_t s_projected_first[VK_TBUF_VERTS/3 + 1];

static void projection_reset(VkProjectedChunk *chunk) {
    for (; chunk; chunk = chunk->next) chunk->used = 0;
}

static void projection_free(VkProjectedChunk *chunk) {
    while (chunk) {
        VkProjectedChunk *next = chunk->next;
        p_vkUnmapMemory(s_dev, chunk->memory);
        p_vkDestroyBuffer(s_dev, chunk->buffer, NULL);
        p_vkFreeMemory(s_dev, chunk->memory, NULL);
        free(chunk);
        chunk = next;
    }
}

static void projection_shutdown(void) {
    for (int i = 0; i < VK_FRAMES; ++i) {
        projection_free(s_projected_replay[i]);
        s_projected_replay[i] = NULL;
    }
    for (int i = 0; i < VK_WORK_PAGES; ++i) projection_free(s_work_pages[i].projected);
    free(s_projection_scratch.data);
    s_projection_scratch = (GpuTemporalBuffer){0};
}

static VkProjectedChunk *projection_chunk(VkProjectedChunk **head, size_t bytes) {
    while (*head && (*head)->size - (*head)->used < bytes) head = &(*head)->next;
    if (*head) return *head;
    VkProjectedChunk *chunk = calloc(1,sizeof *chunk);
    if (!chunk) return NULL;
    chunk->size = SDL_max(bytes, 1024u * 1024u);
    void *map = NULL;
    if (!create_mapped_buffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,chunk->size,&chunk->buffer,&chunk->memory,&map)) {
        free(chunk);
        return NULL;
    }
    chunk->map = map;
    *head = chunk;
    return chunk;
}

static int project_vertices(VkProjectedChunk **page, const void *source, uint32_t count, int textured,
                            float cx, float cy, int remap, VkProjectedRange *out) {
    const PsxCameraProjection lens = vk_view_lens();
    if (!lens.compression || !count || count % 3 || (remap && count > VK_TBUF_VERTS)) return 0;
    const int stride = textured ? TEXV : 10, place = textured ? 19 : 6, depth = textured ? 23 : 9;
    const size_t bytes = stride * sizeof(float);
    const double half_width = s_wide_w / (2.0 * s_view.focal_x), half_height = 120.0 / s_view.focal_y;
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    int reuse[PSX_VIEW_PIECES_MAX];
    uint32_t used = 0;
    int changed = 0;
    for (uint32_t first = 0; first < count; first += 3) {
        if (remap) s_projected_first[first / 3] = used;
        const unsigned char *src = (const unsigned char *)source + first * bytes;
        float tri[3][TEXV];
        for (int j = 0; j < 3; ++j) memcpy(tri[j], src + j*bytes, bytes);
        int world = textured ? tri[0][24] > 0.5f : tri[0][9] || tri[1][9] || tri[2][9];
        int split = -1;
        PsxCameraRay rays[3];
        if (world) {
            for (int j = 0; j < 3; ++j) {
                const double weight = tri[j][place+2];
                rays[j] = (PsxCameraRay){(tri[j][place] - cx*weight)/s_view.focal_x,
                                         (tri[j][place+1] - cy*weight)/s_view.focal_y,weight};
                if (!isfinite(rays[j].x+rays[j].y+weight)) return 0;
            }
            split = psx_view_split_triangle_reuse(rays,half_width,half_height,pieces,reuse);
            changed = 1;
        }
        const unsigned produced = split < 0 ? 3u : (unsigned)split;
        if (!produced) continue;
        const size_t need = ((size_t)used + produced) * bytes;
        if (need > 64u * 1024u * 1024u) return 0;
        unsigned char *store = gpu_temporal_reserve(&s_projection_scratch, need);
        if (!store) return 0;
        unsigned char *dst = store + used*bytes;
        used += produced;
        if (!world) { memcpy(dst,src,3*bytes); continue; }
        for (unsigned j = 0; j < produced; ++j) {
            if (split >= 0 && reuse[j] >= 0) {
                memcpy(dst+j*bytes,dst+(size_t)reuse[j]*bytes,bytes);
                continue;
            }
            float vertex[TEXV];
            if (split < 0) memcpy(vertex,tri[j],bytes);
            else {
                const PsxViewCorner corner = pieces[j];
                const double depths[3] = {rays[0].z,rays[1].z,rays[2].z};
                const PsxViewCorner screen = psx_view_affine_weights(corner,depths);
                memcpy(vertex,tri[0],bytes);
                for (int k = 0; k < stride; ++k) {
                    if (textured && ((k >= 8 && k <= 18) || k == 22 || k == 24 || (k >= 31 && k <= 36))) continue;
                    const double values[3] = {tri[0][k],tri[1][k],tri[2][k]};
                    const int affine = textured ? ((k >= 4 && k <= 7) || (k >= 2 && k <= 3 && tri[0][22] <= .5f) ||
                                                   k == 29 || k == 30) : (k >= 2 && k <= 5);
                    vertex[k] = (float)psx_view_mix(affine ? screen : corner,values);
                }
            }
            const double weight = vertex[place+2];
            const PsxCameraRay point = {(vertex[place]-cx*weight)/s_view.focal_x,
                                        (vertex[place+1]-cy*weight)/s_view.focal_y,weight};
            const PsxCameraPoint projected = psx_camera_project(lens,point);
            vertex[place] = (float)(cx*projected.depth + projected.x);
            vertex[place+1] = (float)(cy*projected.depth + projected.y);
            vertex[place+2] = (float)projected.depth;
            if (vertex[depth] != 0.0f) vertex[depth] = (float)(projected.depth - (weight-vertex[depth]));
            memcpy(dst + j*bytes,vertex,bytes);
        }
    }
    if (!changed) return 0;
    if (remap) s_projected_first[count/3] = used;
    if (!used) { *out = (VkProjectedRange){0}; return 1; }
    VkProjectedChunk *chunk = projection_chunk(page,used*bytes);
    if (!chunk) return 0;
    unsigned char *vertices = chunk->map + chunk->used;
    memcpy(vertices,s_projection_scratch.data,used*bytes);
    *out = (VkProjectedRange){chunk->buffer,chunk->used,vertices,used};
    chunk->used += used*bytes;
    return 1;
}
