#pragma once

#include <stdint.h>

/* These emitter revisions produce the same serialized guest machine; regenerated overlay binaries keep their own key. */
static inline uint32_t disruptor_state_codegen_hash(uint32_t hash) {
    if (hash == 0xfdf5a298u) return 0x798a66beu;
    if (hash == 0x05213eb8u) return 0x6a62ad53u;
    if (hash == 0xc48d57f9u) return 0x798a66beu;
    if (hash == 0xe9d1c369u) return 0x6a62ad53u;
    if (hash == 0x24be857au) return 0x798a66beu;
    if (hash == 0x47fa7585u) return 0x6a62ad53u;
    if (hash == 0xa059c558u) return 0x798a66beu;
    if (hash == 0x4530b814u) return 0x6a62ad53u;
    if (hash == 0x671c55c0u) return 0x798a66beu;
    if (hash == 0x827f1c05u) return 0x6a62ad53u;
    if (hash == 0x161326a4u) return 0x798a66beu;
    if (hash == 0xda05ef46u) return 0x6a62ad53u;
    return hash;
}
