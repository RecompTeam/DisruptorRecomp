/* Both command encoders use the same material decisions before packing backend-specific vertices. */
uint32_t gpu_scene_tick(void) { return s_factory_water_ticks; }

uint64_t gpu_scene_flow_clock(void) {
    return psx_world_flow_mission(s_level_material_mission) ? (uint64_t)gpu_scene_tick() + 1u : 0u;
}

float gpu_scene_flash(int semi, const int x[3], const int y[3], const uint16_t colours[3]) {
    return psionic_flash(s_psionic_timers,semi,x,y,colours);
}

void gpu_scene_material(GpuSceneMaterial *out, uint16_t page, uint16_t x, uint16_t y,
    const int us[3], const int vs[3], const int xs[3], const int ys[3], const int *limits,
    int semi, int raw, int sprite, int precise, const uint64_t ids[3], const PsxCameraPresentBand *camera) {
    const unsigned format = page & 0x1e0u;
    if (sprite && ((semi == 1 && (format == 0xa0 || format == 0x20)) ||
                   (semi == 2 && format == 0x40) || (semi < 0 && format == 0x80))) {
        const GpuBlastAnimation blast = ctx_blast_animation();
        if (blast.next) {
            out->tag = -(float)(blast.next + 1u);
            out->phase = (float)blast.previous;
            out->detail = blast.sizes && limits ? -(float)blast.sizes : (float)blast.fade_ticks;
            out->tick = blast.tick;
            return;
        }
    }
    out->tick = gpu_scene_tick();
    if (!sprite && !precise && !raw && semi == 1) {
        if (!limits && shock_segment(s_shock_strip,page,x,y,us,vs)) {
            out->tag = -33554432.f;
            out->phase = (float)(4u * (1u - (out->tick & 1u)));
            return;
        }
        const int zodiac = limits ? zodiac_tile(page,x,y,limits) : -1;
        if (zodiac >= 0) {
            const int column = SDL_min(xs[0],SDL_min(xs[1],xs[2])) / 32 & 15;
            const int row = SDL_min(ys[0],SDL_min(ys[1],ys[2])) % 240 / 32 & 7;
            out->tag = 8.f;
            out->phase = (float)(zodiac | (int)(out->tick & 3u)<<6 | column<<8 | row<<12);
            return;
        }
    }
    if (limits && !precise && !sprite && semi == 0) {
        if (hud_panel_backing(page,x,y,limits)) { out->tag=4.f; return; }
        if (!raw && phase_ring(page,x,y,limits)) { out->tag=12.f; return; }
    }
    if (!sprite && precise && x == 320 && y == 336) {
        const int frame = archive_terminal_frame(page,x,y,us,vs,ids);
        if (frame) { out->tag = -(float)frame; return; }
    }
    out->family = level_material(page,x,y,us,vs);
    if (!out->family) return;
    if (out->family == 1 && psx_world_flow_mission(s_level_material_mission)) {
        if (!precise) return;
        if (!rth_replaying()) gpu_current_dream_origin();
        if (!s_static_fog_origin.valid) return;
        for (int j=0; j<3; ++j) {
            const int valid=s_level_material_mission == 6 ? psx_mars_river_point(ids[j],s_static_fog_origin.offset,out->flow[j])
                : s_level_material_mission == 9 ? psx_io_lava_point(ids[j],s_static_fog_origin.offset,out->flow[j])
                : psx_dream_lava_point(ids[j],s_static_fog_origin.offset,out->flow[j]);
            if (!valid) return;
        }
        out->world_flow = 1;
        if (camera && camera->valid && camera->material_clock)
            out->tick = (uint32_t)(camera->material_clock - 1u);
    }
    out->tag = (float)out->family;
    if (out->family == 1) out->phase = (float)(out->tick & 65535u);
    if (out->family == 2 && s_level_material_mission == 13)
        out->phase = (float)ctx_fortress_pool_shift(page,x,y,us[0],vs[0]);
}
