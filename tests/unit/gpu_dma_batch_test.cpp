#include "dma.h"
#include "dma_gpu_ll.h"
#include "gpu.h"
#include "interrupts.h"
#include "mod_memory.h"
#include "psx_cycle_freeze.h"
#include "psx_cycles.h"

#include <array>
#include <cstdio>
#include <cstdlib>

namespace {

std::array<uint32_t, 64> ram{};
std::array<uint32_t, 4> emitted{};
uint32_t emitted_count = 0, native_spans = 0, completions = 0;
uint32_t clock_scale = 1u;
uint64_t next_vblank = 0;
bool busy_mdec = false, parser_idle = true, native_fixture = false;
uint32_t other_event = UINT32_MAX;
std::array<uint32_t, 4> sources{};
std::array<uint64_t, 4> emitted_cycles{};
uint64_t completion_cycle = 0;

void require(bool condition, const char *message) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
}

uint32_t resolve(void *, uint32_t address) { return address & 0xFCu; }
uint32_t read_word(void *, uint32_t address) { return ram[resolve(nullptr, address) / 4u]; }
int begin_node(void *, uint32_t, uint32_t) { return 1; }
void emit_word(void *, uint32_t address, uint32_t value) {
    require(emitted_count < emitted.size(), "the list cannot emit beyond its payload");
    sources[emitted_count] = address;
    emitted_cycles[emitted_count] = psx_cycle_count;
    emitted[emitted_count++] = value;
}
void complete(void *, int hit_limit) {
    require(!hit_limit, "the terminating node should finish normally");
    ++completions;
    completion_cycle = psx_cycle_count;
}

constexpr DMAGPULinkedListOps operations{resolve, read_word, nullptr, begin_node, emit_word, complete};

}  // namespace

extern "C" {

int g_dma_exec_depth = 0, g_dma_cur_ch = 2, g_ls_mode = 0, g_ls_replay_active = 0, g_ram_read_watch_active = 0;
volatile int g_ds_recording = 0;
int psx_in_device_service = 0, g_event_step_conservative = 0, g_psx_guest_time_frozen = 0;
int g_psx_render_pass_active = 0;
int psx_netplay_active(void) { return 0; }
uint64_t psx_cycle_count = 100u;
uint32_t g_psx_ram_mask = 0xFFu;

void dma_debug_get_state(DMADebugState *out) {
    *out = {};
    out->channels[0].active = static_cast<uint8_t>(busy_mdec);
}
uint8_t *memory_get_ram_ptr(void) { return reinterpret_cast<uint8_t *>(ram.data()); }
uint32_t psx_mod_gpu_dma_resolve_address(uint32_t address) { return resolve(nullptr, address); }
uint32_t psx_mod_gpu_dma_memory_bytes(void) { return 0; }
const uint8_t *psx_mod_gpu_dma_memory_data(void) { return nullptr; }
uint32_t psx_guest_cycle_scale(void) { return clock_scale; }
uint32_t interrupts_cycles_to_vblank(void) {
    return next_vblank >= psx_cycle_count ? static_cast<uint32_t>(next_vblank - psx_cycle_count) : UINT32_MAX;
}
uint32_t psx_gpu_hold_quiet_cycles(void) {
    if (busy_mdec) return 0;
    const uint32_t vblank = interrupts_cycles_to_vblank();
    return vblank < other_event ? vblank : other_event;
}
int gpu_gp0_at_command_boundary(void) { return parser_idle; }
int gpu_gp0_command_word_count(uint8_t opcode) {
    if (opcode == 0x20u) return 4;
    if (opcode == 0x02u) return 3;
    if (opcode == 0x00u || opcode == 0xE1u || opcode == 0x1Fu) return 1;
    return 0;
}
uint32_t gpu_gp0_words_to_boundary(uint8_t opcode) {
    if (opcode == 0x02u) return 3u;
    if (opcode == 0x1Fu || opcode == 0xE1u) return 1u;
    return 4u;
}
uint32_t gpu_write_gp0_words(uint32_t address, const uint8_t *data, uint32_t count) {
    const uint8_t opcode = data[3];
    const uint32_t boundary = gpu_gp0_words_to_boundary(opcode);
    const uint32_t used = count < boundary ? count : boundary;
    if (used < 2u) return 0;
    ++native_spans;
    require(native_fixture || address == 0x44u + emitted_count * 4u, "the native span retains its packet address");
    for (uint32_t i = 0; i < used; ++i) {
        const uint32_t source = address + i * 4u;
        emit_word(nullptr, source, read_word(nullptr, source));
    }
    if (opcode == 0x02u) ram[0x50 / 4] = 0x1F000000u;
    return used;
}

}  // extern "C"

namespace {

void service(DMAGPULinkedList &list, uint32_t cycles) {
    psx_cycle_count += cycles;
    ++g_dma_exec_depth;
    dma_gpu_ll_advance(&list, cycles * clock_scale, &operations, nullptr);
    --g_dma_exec_depth;
}

}  // namespace

static DMAGPULinkedList fixture_list;
static unsigned requests;
static uint32_t first_device_step;

static void service_native(uint32_t cycles) {
    ++requests;
    first_device_step = dma_gpu_ll_cycles_to_event(&fixture_list);
    while (cycles) {
        const uint32_t due = dma_gpu_ll_cycles_to_event(&fixture_list);
        const uint32_t step = due < cycles ? due : cycles;
        if (step > 1 && step == due) {
            service(fixture_list, step - 1);
            service(fixture_list, 1);
        } else {
            service(fixture_list, step);
        }
        cycles -= step;
    }
}

static int native_lists() {
    native_fixture = true;
    g_dma_exec_depth = 1;
    DMAGPULinkedList &list = fixture_list;
    const auto start = [&] {
        ram[0x40 / 4] = 0x80;          // empty OT tag
        ram[0x80 / 4] = 0x02000098;    // one triangle split across nodes
        ram[0x84 / 4] = 0x20000000;
        ram[0x88 / 4] = 0x11;
        ram[0x98 / 4] = 0x02FFFFFF;
        ram[0x9C / 4] = 0x22;
        ram[0xA0 / 4] = 0x33;
        emitted_count = completions = requests = 0;
        dma_gpu_ll_start(&list, 0x40u, 8);
    };
    const auto submit = [&] { return dma_gpu_ll_submit_native(&list, service_native); };
    const auto fallback = [&] {
        require(!submit() && !requests, "a refused plan does no work");
        dma_gpu_ll_cancel(&list);
    };
    start();
    const auto began = psx_cycle_count;
    require(submit() == 7u && requests == 1 && first_device_step == 7u,
            "a quiet three-node draw list completes inside one native call");
    require(completions == 1 && completion_cycle == began + 7 && list.total_words == 7 && list.nodes_processed == 3 &&
            sources == std::array<uint32_t,4>{0x84,0x88,0x9C,0xA0} &&
            emitted == std::array<uint32_t,4>{0x20000000,0x11,0x22,0x33},
            "live bytes, packet source addresses, completion cycle and order survive the split packet");
    clock_scale = 4;
    start();
    require(submit() == 7 && requests == 1 && completion_cycle == began + 9 && list.total_words == 7,
            "the scaled last word completes once on the correct cycle");
    clock_scale = 1;
    start(); next_vblank = psx_cycle_count + 7; fallback(); next_vblank = 0;
    start(); busy_mdec = true; fallback(); busy_mdec = false;
    start(); g_ram_read_watch_active = 1; fallback(); g_ram_read_watch_active = 0;
    start(); g_psx_render_pass_active = 1; fallback(); g_psx_render_pass_active = 0;
    start(); parser_idle = false; fallback(); parser_idle = true;
    for (const uint32_t op : {0x1Fu,0x48u,0xA0u,0xC0u}) {
        start(); ram[0x84 / 4] = op << 24; fallback();
    }
    for (const uint32_t scale : {1u, 4u}) {
        clock_scale = scale;
        uint64_t reference_edge = 0;
        for (const bool native : {false, true}) {
            start();
            ram[0x84 / 4] = 0xE1000000u;
            const auto kick = psx_cycle_count;
            if (native) {
                require(submit() == 7 && requests == 1, "the native list is submitted in one CPU request");
            } else {
                while (list.active) service(list, dma_gpu_ll_cycles_to_event(&list));
            }
            require(emitted_count == 4 && sources[0] == 0x84 && emitted[0] == 0xE1000000u,
                    "the E1 state command was executed at its guest source");
            const auto edge = emitted_cycles[0] - kick;
            require(edge == (3u + scale - 1u) / scale, "E1 executes on its third transferred word");
            if (native) require(edge == reference_edge, "native and incremental E1 execution cycles match");
            else reference_edge = edge;
        }
    }
    clock_scale = 1;
    start(); dma_gpu_ll_forget_cpu_hold(&list); fallback();
    start(); ram[0x40 / 4] = 0x40; fallback();
    start();
    const auto interleaved = psx_cycle_count;
    other_event = 3;
    require(!submit() && !requests, "a three-cycle device boundary rejects the seven-word prediction");
    service(list, 3);
    other_event = UINT32_MAX;
    ram[0x98 / 4] = 0x00FFFFFFu;  // the other event changes a future tag
    ram[0x88 / 4] = 0x44;
    require(!submit(), "no plan persists past the caller that changes RAM");
    while (list.active) service(list, dma_gpu_ll_cycles_to_event(&list));
    require(completions == 1 && completion_cycle == interleaved + 5 && emitted_count == 2 && emitted[1] == 0x44,
            "a shortened live list raises completion two cycles earlier, with the changed argument");
    std::puts("native GPU list: PASS");
    return 0;
}

int main(int argc, char **) {
    if (argc > 1) return native_lists();
    DMAGPULinkedList list{};
    g_dma_exec_depth = 1;
    ram[0x40 / 4] = 0x04FFFFFFu;
    for (uint32_t i = 0; i < 4u; ++i) ram[0x44 / 4 + i] = i + 1u;
    dma_gpu_ll_start(&list, 0x40u, 8u);
    require(dma_gpu_ll_cycles_to_event(&list) == 1u, "the header costs one cycle");
    service(list, 1u);
    next_vblank = psx_cycle_count + 2u;
    require(dma_gpu_ll_cycles_to_event(&list) == 2u, "a batch stops at VBlank before the clock changes");
    service(list, 2u);
    require(list.active && list.payload_index == 2u && native_spans == 1u && completions == 0u,
            "an earlier device event only transfers the elapsed prefix");
    next_vblank = 0;
    clock_scale = 2u;
    require(dma_gpu_ll_cycles_to_event(&list) == 1u, "the next batch accounts for the new clock multiplier");
    ram[0x50 / 4] = 0x1234u;
    service(list, 1u);
    require(emitted_count == 4u && emitted == std::array<uint32_t, 4>{1u, 2u, 3u, 0x1234u},
            "a word is read when its transfer is due");
    require(completions == 1u && !list.active && list.total_words == 5u,
            "one completion counts all words and the header");

    emitted_count = native_spans = completions = 0u;
    clock_scale = 1u;
    ram[0x44 / 4] = 0x02000000u;
    ram[0x50 / 4] = 0xE1000000u;
    dma_gpu_ll_start(&list, 0x40u, 8u);
    service(list, 1u);
    clock_scale = 4u;
    service(list, 1u);
    require(emitted_count == 4u && native_spans == 1u && completions == 1u && emitted[3] == 0x1F000000u,
            "a short command span leaves the next command to be read in the same cycle");

    busy_mdec = true;
    clock_scale = 1u;
    dma_gpu_ll_start(&list, 0x40u, 8u);
    service(list, 1u);
    require(dma_gpu_ll_cycles_to_event(&list) == 1u, "another DMA writer requires word-by-word service");
    dma_gpu_ll_cancel(&list);
    busy_mdec = false;
    emitted_count = native_spans = completions = 0u;
    ram[0xF8 / 4] = 0x02FFFFFFu;
    ram[0xFC / 4] = 0x1122u;
    ram[0] = 0x3344u;
    dma_gpu_ll_start(&list, 0xF8u, 8u);
    service(list, 1u);
    clock_scale = 2u;
    service(list, 1u);
    require(native_spans == 0u && completions == 1u && emitted_count == 2u &&
                emitted[0] == 0x1122u && emitted[1] == 0x3344u,
            "a batch crossing the RAM mirror reads its words through their separate addresses");
    std::puts("gpu_dma_batch: PASS");
}
