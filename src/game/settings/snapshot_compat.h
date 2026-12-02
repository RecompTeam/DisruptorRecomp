#pragma once

#include <stdint.h>

/* These emitter revisions produce the same serialized guest machine; regenerated overlay binaries keep their own key. */
static inline uint32_t disruptor_state_codegen_hash(uint32_t hash) {
    if (hash == 0xfdf5a298u) return 0x798a66beu;
    if (hash == 0x05213eb8u) return 0x6a62ad53u;
    return hash;
}
