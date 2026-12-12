#ifndef PSXRECOMP_GPU_DDGI_PROBE_HISTORY_H
#define PSXRECOMP_GPU_DDGI_PROBE_HISTORY_H

#include <stdint.h>

enum { DDGI_PROBE_IRR, DDGI_PROBE_DIST, DDGI_PROBE_STATE, DDGI_PROBE_FIELDS };

typedef struct DdgiProbePicture {
    uint64_t stamp;
    uint32_t epoch, tick;
    int bank, origin[3];
} DdgiProbePicture;

static inline DdgiProbePicture psx_ddgi_causal_probe(const DdgiProbePicture *left, const DdgiProbePicture *right, float phase) {
    const DdgiProbePicture *wanted = phase >= 1.0f ? right : left;
    const DdgiProbePicture dark = {0, 0, 0, 0, {0, 0, 0}};
    return wanted ? *wanted : dark;
}

/* A recycled slot overwrites all three fields before it can inherit a different cell's history. */
static inline unsigned psx_ddgi_probe_writes(int fresh, int update_half, int traced, int could_glow) {
    if (fresh || traced) return (1u << DDGI_PROBE_FIELDS) - 1u;
    return update_half && could_glow ? 1u << DDGI_PROBE_IRR : 0u;
}

static inline int psx_ddgi_probe_matching_tile(uint64_t source, uint64_t target, int fresh) {
    return fresh || source == target;
}

#endif
