static struct {
    int on, rows, power, count;
    float start, step, side;
    int blocks[128];
    int prior_x, prior_y, prior_first, valid;
} s_fade = {.power = 1, .step = 1};
void vk_renderer_set_fade(int on, int rows, float start, float step, float side, int power) {
    vkrt_barrier();
    step = step > 0 ? step : 1;
    power = SDL_clamp(power, 1, 3);
    if (s_fade.on == (on != 0) && s_fade.rows == rows && s_fade.start == start && s_fade.step == step &&
        s_fade.side == side && s_fade.power == power)
        return;
    flush_tex_batch();
    between_invalidate();
    s_fade.valid = 0;
    s_fade.on = on != 0;
    s_fade.rows = rows;
    s_fade.start = start;
    s_fade.step = step;
    s_fade.side = side;
    s_fade.power = power;
}
void vk_renderer_set_fade_blocks(const int *blocks, int count) {
    vkrt_barrier();
    count = blocks ? SDL_clamp(count, 0, 64) : 0;
    size_t bytes = (size_t)count * 2 * sizeof(int);
    if (s_fade.count == count && (!bytes || !memcmp(s_fade.blocks, blocks, bytes)))
        return;
    flush_tex_batch();
    between_invalidate();
    if (bytes)
        memcpy(s_fade.blocks, blocks, bytes);
    s_fade.count = count;
    s_fade.valid = 0;
}
static int palette_first(int x, int y) {
    if (!s_fade.on || s_fade.rows < 2)
        return -1;
    if (s_fade.valid && s_fade.prior_x == x && s_fade.prior_y == y)
        return s_fade.prior_first;
    int first = -1;
    for (int i = 0; i < s_fade.count; ++i) {
        int row = s_fade.blocks[2 * i + 1];
        if (s_fade.blocks[2 * i] == x && y >= row && y < row + s_fade.rows) {
            first = row;
            break;
        }
    }
    s_fade.valid = 1;
    s_fade.prior_x = x;
    s_fade.prior_y = y;
    s_fade.prior_first = first;
    return first;
}
static void palette_push(TexPush *p, float center) {
    p->fade[0] = s_fade.start;
    p->fade[1] = s_fade.step;
    p->fade[2] = (float)(s_fade.on ? s_fade.rows : 0);
    p->fade[3] = s_fade.side;
    p->sky[0] = center;
    p->sky[1] = SDL_max(s_view.center_x, 1.f);
    p->sky[2] = (float)s_fade.power;
}
/* The display-only half-pixel underlay follows the actual triangle's projected edges. */
static void grow_offsets(TexVert *v) {
    float xy[3][2];
    for (int j = 0; j < 3; ++j) {
        if (!(v[j].v[21] > .0001f))
            return;
        xy[j][0] = v[j].v[19] / v[j].v[21];
        xy[j][1] = v[j].v[20] / v[j].v[21];
    }
    float area = (xy[1][0] - xy[0][0]) * (xy[2][1] - xy[0][1]) - (xy[1][1] - xy[0][1]) * (xy[2][0] - xy[0][0]);
    if (fabsf(area) < 1.e-5f)
        return;
    const float sign = area > 0 ? 1.f : -1.f;
    float normals[3][2];
    for (int j = 0; j < 3; ++j) {
        int next = (j + 1) % 3;
        float dx = xy[next][0] - xy[j][0], dy = xy[next][1] - xy[j][1], len = hypotf(dx, dy);
        if (len < .001f)
            return;
        normals[j][0] = sign * dy / len;
        normals[j][1] = -sign * dx / len;
    }
    for (int j = 0; j < 3; ++j) {
        int prev = (j + 2) % 3;
        float scale = .25f / fmaxf(.25f, 1.f + normals[prev][0] * normals[j][0] + normals[prev][1] * normals[j][1]);
        v[j].v[27] = scale * (normals[j][0] + normals[prev][0]);
        v[j].v[28] = scale * (normals[j][1] + normals[prev][1]);
    }
}
