#include "gpu_vram_dirty.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

int main() {
    constexpr size_t words = GPU_VRAM_DIRTY_W * GPU_VRAM_DIRTY_H;
    constexpr size_t page_bytes = 4096;
    std::vector<uint16_t> guest(words), rendered(words);
    GpuVramMirrorWrites guest_writes{}, render_writes{};
    g_vram_mirror_writes = &guest_writes;
    if (gpu_vram_mirror_copy(guest.data(), rendered.data(), &guest_writes, &render_writes, 0) != 0) return 1;

    guest.back() = 0xfff0;
    gpu_vram_dirty_mark_row(511);
    std::thread worker([&] {
        g_vram_mirror_writes = &render_writes;
        rendered.front() = 0x7fff;
        gpu_vram_dirty_mark_rect(0, 511, 1, 2);
    });
    worker.join();
    if (g_vram_mirror_writes != &guest_writes ||
        gpu_vram_mirror_copy(guest.data(), rendered.data(), &guest_writes, &render_writes, 0) != 2 * page_bytes ||
        guest != rendered) return 2;

    gpu_vram_dirty_set_tracking(1);
    gpu_vram_dirty_clear();
    guest[128 * GPU_VRAM_DIRTY_W] = 77;
    gpu_vram_dirty_mark_rows(127, 2);
    if (gpu_vram_mirror_copy(rendered.data(), guest.data(), &guest_writes, &render_writes, 0) != 2 * page_bytes ||
        guest != rendered || gpu_vram_dirty_row_count() != 2) return 3;
    gpu_vram_dirty_set_tracking(0);

    std::fill(guest.begin(), guest.end(), 0x7123);
    gpu_vram_dirty_mark_all();
    if (gpu_vram_mirror_copy(rendered.data(), guest.data(), &guest_writes, &render_writes, 0) != words * sizeof(uint16_t) ||
        guest != rendered) return 4;
    guest[417] ^= 1;
    if (gpu_vram_mirror_copy(rendered.data(), guest.data(), &guest_writes, &render_writes, 1) != words * sizeof(uint16_t) ||
        guest != rendered) return 5;
    g_vram_mirror_writes = nullptr;
    std::puts("VRAM handovers copy the authoritative side for guest writes, wrapped uploads and retained raw pointers");
    return 0;
}
