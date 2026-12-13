/* The four vertex records still contain the screen position, depth and lit colour used by the mesh renderer. */
static void keep_pitched_view_face(const CPUState *cpu) {
    using namespace disruptor::marked_corners;
    if (!cpu || !cpu->gpr[1] || !vk_renderer_collecting_view_faces() ||
        (cpu->gpr[1] & ~(kAbove | kBelow | kLeft | kRight)) || cpu->gpr[23] || (cpu->gpr[30] & 1u))
        return;
    std::array<uint32_t, 4> screen{};
    const uint8_t *ram = memory_get_ram_ptr(), *scratch = memory_get_scratchpad_ptr();
    if (!ram || !scratch)
        return;
    const auto word_at = [](const uint8_t *bytes) {
        return uint32_t{bytes[0]} | (uint32_t{bytes[1]} << 8) | (uint32_t{bytes[2]} << 16) | (uint32_t{bytes[3]} << 24);
    };
    for (int i = 0; i < 4; ++i) {
        const uint32_t record = cpu->gpr[8 + i];
        if (!valid_main_ram_pointer(record, 11))
            return;
        screen[i] = word_at(ram + (record - kRamFirst) + 4);
    }
    if (!vk_renderer_view_bounds_intersect(screen.data()))
        return;
    PsxViewQuad face{};
    uint32_t colors[4]{};
    int depth_sum = 0;
    for (int i = 0; i < 4; ++i) {
        const uint32_t record = cpu->gpr[8 + i], word = cpu->gpr[12 + i];
        const int x = static_cast<int16_t>(screen[i]), y = static_cast<int16_t>(screen[i] >> 16);
        const int depth = static_cast<int>((word >> 16) & 0x7fffu);
        if (depth <= static_cast<int>(kNearDepth) || ((word & kMarked) && std::abs(x - kLightCentre) < kLightReach))
            return;
        depth_sum += depth;
        int32_t x16 = 0, y16 = 0;
        uint16_t camera_z = 0;
        uint64_t id = 0;
        auto &corner = face.corner[i];
        if (gte_precision_load_word_ex(record + 4, screen[i], &x16, &y16, &camera_z) == GTE_PRECISION_LOOKUP_ACCEPTED &&
            camera_z) {
            corner.x = static_cast<float>(x16) / 65536.f;
            corner.y = static_cast<float>(y16) / 65536.f;
            corner.depth = camera_z;
            (void)gte_precision_load_identity(record + 4, screen[i], &id);
        } else {
            corner.x = static_cast<float>(x);
            corner.y = static_cast<float>(y);
            corner.depth = static_cast<float>(depth * 8);
        }
        corner.identity = id;
        colors[i] = word_at(ram + (record - kRamFirst) + 8);
        corner.rgb = colors[i] & 0xffffffu;
    }
    const auto flags = cpu->gpr[7];
    if (!(flags & disruptor::quad_visibility::kTwoSided)) {
        const auto sign = flags & disruptor::quad_visibility::kReverseWinding ? -1 : 1;
        const auto a = sign * disruptor::quad_visibility::signed_area(screen, 0, 1, 2);
        const auto b = sign * disruptor::quad_visibility::signed_area(screen, 0, 2, 3);
        if (flags & disruptor::quad_visibility::kBothTriangles    ? a < 0 && b < 0
            : flags & disruptor::quad_visibility::kSecondTriangle ? b < 0
                                                                  : a < 0)
            return;
    }
    const uint32_t command = (colors[0] + cpu->gpr[31]) >> 24;
    if (!psx_view_opaque_quad(command))
        return;
    const uint32_t table = cpu->gpr[24], index = (cpu->gpr[6] & 0xffcu) * 2u;
    if (!valid_main_ram_pointer(table, index + 7))
        return;
    const uint32_t first = word_at(ram + (table - kRamFirst) + index),
                   second = word_at(ram + (table - kRamFirst) + index + 4);
    const int average = depth_sum / 4;
    const auto fade = std::clamp<int64_t>((int64_t{average} - static_cast<int32_t>(cpu->gpr[30])) / 64, 0, 11);
    face.clut = static_cast<uint16_t>((first >> 16) + (fade << 6));
    face.page = static_cast<uint16_t>(second >> 16);
    face.command = static_cast<uint8_t>(command);
    face.order = (average + static_cast<int>(flags & 0xf0u)) / 8;
    face.bucket = face.before = 0xffffffu;
    const uint32_t offset = static_cast<uint32_t>(face.order) * 4u, ot = cpu->gpr[28];
    if (face.order < 512 && valid_main_ram_pointer(ot, offset + 3u)) {
        face.bucket = psx_mod_gpu_dma_resolve_address(ot + offset) & 0xffffffu;
        uint32_t next = word_at(ram + (ot - kRamFirst) + offset) & 0xffffffu;
        if (next != 0xffffffu)
            face.before = psx_mod_gpu_dma_resolve_address(next) & 0xffffffu;
    }
    const uint8_t u = static_cast<uint8_t>(first), v = static_cast<uint8_t>(first >> 8);
    face.corner[0].u = u;
    face.corner[0].v = v;
    face.corner[1].u = static_cast<uint8_t>(second);
    face.corner[1].v = static_cast<uint8_t>(second >> 8);
    face.corner[2].u = static_cast<uint8_t>(u + 31);
    face.corner[2].v = static_cast<uint8_t>(v + 31);
    face.corner[3].u = u;
    face.corner[3].v = face.corner[2].v;
    const auto span_left = static_cast<int32_t>(word_at(scratch + (kSpanLeft - 0x1f800000u))),
               span_right = static_cast<int32_t>(word_at(scratch + (kSpanRight - 0x1f800000u)));
    const auto sides = cpu->gpr[1];
    bool above = true, below = true, left = true, right = true;
    for (const auto point : screen) {
        const int x = static_cast<int16_t>(point), y = static_cast<int16_t>(point >> 16);
        above &= y < 0;
        below &= y > 240;
        left &= x < 0;
        right &= x > 320;
    }
    if (!((above && (sides & kAbove)) || (below && (sides & kBelow)) || (left && span_left <= 0 && (sides & kLeft)) ||
          (right && span_right >= 320 && (sides & kRight))))
        return;
    face.left = span_left > 0 ? span_left : -1048576;
    face.right = span_right < 320 ? span_right : 1048576;
    if (face.left < face.right)
        vk_renderer_stage_view_quad(&face);
}
