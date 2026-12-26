#ifndef PSX_GPU_VK_BATCH_H
#define PSX_GPU_VK_BATCH_H

#include <math.h>
#include <stdint.h>

/* A display-only range is visible in the widescreen view but absent from guest VRAM. */
typedef struct {
    uint32_t first, first_run;
    int display_only;
} VkTextureSpan;

static inline uint32_t vk_canonical_indices(uint16_t *indices, const VkTextureSpan *spans,
                                           uint32_t span_count, uint32_t vertices) {
    if (!indices || !spans || span_count < 3 || vertices > UINT16_MAX || spans[0].first) return 0;
    uint32_t used = 0, included = 0;
    for (uint32_t span = 0; span < span_count; ++span) {
        const uint32_t first = spans[span].first;
        const uint32_t limit = span + 1 < span_count ? spans[span+1].first : vertices;
        if (first >= limit || limit > vertices || limit % 3) return 0;
        if (spans[span].display_only) continue;
        for (uint32_t vertex = first; vertex < limit; ++vertex)
            indices[used++] = (uint16_t)vertex;
        ++included;
    }
    return included > 1 ? used : 0;
}

/* Leave a margin before the gap depth 0.99999 and avoid clipping only one of the two passes. */
static inline int vk_world_depth_in_range(float x, float y, float w, float z) {
    return isfinite(x) && isfinite(y) && w >= 0.001f && w <= 1048576.f && z >= 0.00001f*w && z <= 0.9999f*w;
}

#endif
