#include "gpu_ddgi_probe_history.h"

#include <iostream>

int main() {
    const DdgiProbePicture before{47, 2, 100, 1, {12, -9, 3}};
    const DdgiProbePicture after{48, 2, 102, 2, {13, -9, 3}};
    const auto middle = psx_ddgi_causal_probe(&before, &after, 0.999f);
    const auto final = psx_ddgi_causal_probe(&before, &after, 1.0f);
    const auto no_history = psx_ddgi_causal_probe(nullptr, &after, 0.5f);
    if (middle.stamp != 47 || middle.bank != 1 || middle.tick != 100 || middle.origin[0] != 12 ||
        final.stamp != 48 || final.bank != 2 || final.tick != 102 || final.origin[0] != 13 || no_history.stamp != 0) {
        std::cerr << "a fractional picture may not borrow a later atlas or its origin\n";
        return 1;
    }
    const unsigned all_fields = (1u << DDGI_PROBE_FIELDS) - 1u;
    if (psx_ddgi_probe_writes(1, 0, 0, 0) != all_fields || psx_ddgi_probe_writes(0, 1, 1, 0) != all_fields ||
        psx_ddgi_probe_writes(0, 1, 0, 1) != (1u << DDGI_PROBE_IRR) || psx_ddgi_probe_writes(0, 0, 0, 1) != 0u ||
        psx_ddgi_probe_writes(0, 1, 0, 0) != 0u) {
        std::cerr << "fresh and traced tiles replace their fields while untraced light decays on its own half\n";
        return 1;
    }
    if (psx_ddgi_probe_matching_tile(21, 20, 0) || !psx_ddgi_probe_matching_tile(21, 21, 0) ||
        !psx_ddgi_probe_matching_tile(21, 20, 1)) {
        std::cerr << "only a reused stale tile needs a copy before blending\n";
        return 1;
    }
    return 0;
}
