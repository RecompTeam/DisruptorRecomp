#if defined(PSX_HAVE_VULKAN) && defined(PSX_HAS_GAME_HOST)
void psx_vk_sky_light(int level, float light[4]) { ddgi_authored_sky_direction(level,light); }
#endif
#ifdef PSX_HAVE_VULKAN
static unsigned vk_ddgi_program(const char *vertex, const char *fragment) {
    (void)vertex;
    if (fragment == DDGI_TRACE_FS)
        return vk_light_program(VK_LIGHT_TRACE);
    if (fragment == DDGI_UPDATE_FS)
        return vk_light_program(VK_LIGHT_UPDATE);
    if (fragment == DDGI_CLASSIFY_FS)
        return vk_light_program(VK_LIGHT_CLASSIFY);
    if (fragment == DDGI_SUNMAP_FS)
        return vk_light_program(VK_LIGHT_SUNMAP);
    if (fragment == DDGI_AIR_FS)
        return vk_light_program(VK_LIGHT_AIR);
    if (fragment == DDGI_MIX_FS)
        return vk_light_program(VK_LIGHT_MIX);
    if (fragment == DDGI_COPY_FS)
        return vk_light_program(VK_LIGHT_COPY);
    if (fragment == DDGI_FLAT_FS)
        return vk_light_program(VK_LIGHT_FLAT);
    if (fragment == DDGI_LAMP_FS)
        return vk_light_program(VK_LIGHT_LAMP);
    return 0;
}
static DdgiFrame s_vk_light_before, s_vk_light_now;
int psx_ddgi_vk_probe_view(void) { return s_ddgi_light_view; }

int psx_ddgi_render_vk(int source_y, int height, int width, int scale, int target_w, int target_h, int x, int y,
                       int ao_mode, const GpuSceneLighting *light, const float uv[4], const float ao_grid[2],
                       int between, float alpha,
                       int multisamples, const float clear[3]) {
    if (!ddgi_wanted())
        return 0;
    s_ddgi_vk_active = 1;
    s_ddgi_vk_between = vk_renderer_interpolation_enabled();
    ddgi_vk_clear_known = clear != NULL;
    if (clear)
        memcpy(s_ddgi_vk_clear, clear, sizeof s_ddgi_vk_clear);
    ddgi_update((float)source_y + .5f * height);
    if (!s_ddgi_frame_now.valid) {
        s_vk_light_before.valid = s_vk_light_now.valid = 0;
    } else if (!s_vk_light_now.valid || s_ddgi_frame_now.pose != s_vk_light_now.pose ||
               s_ddgi_frame_now.scene.epoch != s_vk_light_now.scene.epoch) {
        s_vk_light_before = s_vk_light_now;
        s_vk_light_now = s_ddgi_frame_now;
    }
    const int context = between ? 1 : 0;
    if (between)
        ddgi_present_between(&s_vk_light_before, &s_vk_light_now, alpha);
    else
        s_ddgi_ctx[0].frame = s_vk_light_now;
    const int w = width * scale, h = VRAM_H * scale;
    const PsxCameraProjection lens = light->lens;
    const float fx = light->projection[0], fy = light->projection[1];
    const float cx = light->projection[2], cy = light->centre_y;
    ddgi_lamp_pass(context, VK_LIGHT_COLOR, VK_LIGHT_DEPTH, fx, fy, cx, cy, w, h, scale,
                   uv[0], uv[1], uv[2], uv[3], target_w, target_h, lens, light->teleport_warp, 0);
    vk_light_fbo(PSXGL_FRAMEBUFFER, 0);
    vk_light_rect(0, x, y, target_w, target_h);
    vk_light_enable(GL_BLEND, 0);
    vk_light_enable(GL_DEPTH_TEST, 0);
    vk_light_enable(GL_SCISSOR_TEST, 0);
    vk_light_color_mask(1, 1, 1, 1);
    vk_light_unit(PSXGL_TEXTURE0 + 1);
    vk_light_bind(GL_TEXTURE_2D, VK_LIGHT_SHADE);
    vk_light_unit(PSXGL_TEXTURE0);
    const DdgiGlow glow = multisamples > 1 ? (DdgiGlow){VK_LIGHT_COLOR_MS, multisamples} : (DdgiGlow){0, 0};
    const int mix =
        vk_light_ok() && ddgi_mix_begin(context, VK_LIGHT_COLOR, VK_LIGHT_DEPTH, glow, fx, fy, cx, cy,
                                        w, h, scale, uv[0], uv[1], uv[2], uv[3], (float)x, (float)y, (float)ao_mode, 0,
                                        lens, ao_grid[0], ao_grid[1]);
    if (mix)
        vk_light_draw(0, 3);
    const int good = mix && vk_light_ok();
    s_ddgi_vk_active = 0;
    return good;
}
void psx_ddgi_end_vk(void) {
    ddgi_level_stop();
    ddgi_level_clear();
    if (s_ddgi_level_cond)
        SDL_DestroyCond(s_ddgi_level_cond);
    if (s_ddgi_level_mutex)
        SDL_DestroyMutex(s_ddgi_level_mutex);
    s_ddgi_level_cond = NULL;
    s_ddgi_level_mutex = NULL;
    s_ddgi_level_set_up = s_ddgi_level_failed = s_ddgi_level_textures = 0;
    s_ddgi_level_built = -1;
    s_ddgi_level_faces_built = 0;
    s_ddgi_level_uploading = 0;
    s_ddgi_level_node_count = 0;
    s_ddgi_source_revision = s_ddgi_incoming_revision = s_ddgi_consumed_revision = 0;
    memset(s_ddgi_uploaded_rows, 0, sizeof s_ddgi_uploaded_rows);
    memset(s_ddgi_uploaded_nodes, 0, sizeof s_ddgi_uploaded_nodes);
    memset(s_ddgi_level_nodes_tex, 0, sizeof s_ddgi_level_nodes_tex);
    memset(s_ddgi_level_tris_tex, 0, sizeof s_ddgi_level_tris_tex);
    memset(s_ddgi_ctx, 0, sizeof s_ddgi_ctx);
    s_ddgi_sunmap_prog = 0;
    s_ddgi_sunmap_failed = 0;
    s_ddgi_sun_set = 0;
    for (int i = 0; i < 2; ++i)
        s_ddgi_sun_maps[i] = (DdgiSunMaps){.detail_latest = DDGI_SUN_DETAIL_LAST};
    s_ddgi_air_fbo = s_ddgi_air_prog = 0;
    s_ddgi_air_last = -1;
    s_ddgi_air_next = 0;
    s_ddgi_air_failed = 0;
    memset(s_ddgi_air_tex, 0, sizeof s_ddgi_air_tex);
    memset(s_ddgi_air_shot, 0, sizeof s_ddgi_air_shot);
    s_ddgi_ready = s_ddgi_failed = s_ddgi_updates = s_ddgi_slots_known = 0;
    ddgi_probe_release(0);
    s_ddgi_probe_seconds = -1;
    s_ddgi_probe_reset = 1;
    free(s_ddgi_nodes);
    s_ddgi_nodes = NULL;
    free(s_ddgi_frame_faces);
    s_ddgi_frame_faces = NULL;
    free(s_ddgi_staging);
    s_ddgi_staging = NULL;
    free(s_ddgi_level);
    s_ddgi_level = NULL;
    free(s_ddgi_level_incoming);
    s_ddgi_level_incoming = NULL;
    free(s_ddgi_level_faces);
    s_ddgi_level_faces = NULL;
    free(s_ddgi_level_nodes);
    s_ddgi_level_nodes = NULL;
    free(s_ddgi_level_tri_staging);
    s_ddgi_level_tri_staging = NULL;
    free(s_ddgi_level_node_staging);
    s_ddgi_level_node_staging = NULL;
    free(s_ddgi_level_emission_game);
    s_ddgi_level_emission_game = NULL;
    free(s_ddgi_level_emission_incoming);
    s_ddgi_level_emission_incoming = NULL;
    free(s_ddgi_level_emission);
    s_ddgi_level_emission = NULL;
    s_ddgi_vk_active = 0;
    s_vk_light_before = (DdgiFrame){0};
    s_vk_light_now = (DdgiFrame){0};
    s_ddgi_frame_now = (DdgiFrame){0};
    s_ddgi_shot_pose = 0;
}
#endif
