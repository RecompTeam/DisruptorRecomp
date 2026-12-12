/* Shadow casters and added lights of a world draw, included once by gpu_ddgi.c.inc: textures read from the CPU copy of VRAM. */

void gpu_ddgi_set_hide_blobs(int enabled) { s_ddgi_hide_blobs = enabled != 0; }
int gpu_ddgi_hide_blobs(void) { return s_ddgi_hide_blobs; }
void gpu_ddgi_set_shadowing(int enabled) {
    s_ddgi_shadowing = enabled != 0;
    if (!enabled) atomic_store(&s_ddgi_shadow_ready, 0);
}
void gpu_ddgi_set_shadow_ready(uint32_t epoch) { atomic_store(&s_ddgi_shadow_ready, epoch); }

static uint16_t ddgi_texel(int u, int v, uint16_t texpage, uint16_t clut) { return psx_ddgi_texel(vram, u, v, texpage, clut); }

static void ddgi_colour5(uint16_t raw, float out[3]) {
    out[0] = (float)(raw & 31) / 31.0f;
    out[1] = (float)((raw >> 5) & 31) / 31.0f;
    out[2] = (float)((raw >> 10) & 31) / 31.0f;
}

static float ddgi_lum(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
static float ddgi_linear(float c) { return powf(c > 0.0f ? c : 0.0f, 2.2f); }

/* What a world face gives off of its own, linear, kept by its picture: the same face is drawn again every frame. */
typedef struct DdgiFace {
    uint64_t key;
    uint32_t stamp;
    float emission[3];
} DdgiFace;

#define DDGI_FACES 8192
#define DDGI_FACE_STEPS 8
static DdgiFace s_ddgi_faces[DDGI_FACES];

/* An added blend's colour, or the bright texels' share of the face: a lamp is often a spot in a larger picture. */
static void ddgi_emission_of(const GpuDdgiTriangle *t, float emission[3]) {
    {
        const int textured = t->flags & 1, raw = t->flags & 4, abr = (t->texpage >> 5) & 3;
        const int added = textured && (t->flags & 2) && (abr == 1 || abr == 3);
        float sum[3] = {0.0f, 0.0f, 0.0f}, glow[3] = {0.0f, 0.0f, 0.0f};
        int seen = 0;
        /* No glow anywhere when its brightest vertex times its palette's brightest colour stays under the threshold. */
        float most = 0.0f;
        for (int v = 0; v < 3; ++v)
            for (int k = 0; k < 3; ++k)
                if (t->colour[v][k] > most) most = t->colour[v][k];
        most /= 255.0f;
        if (textured) {
            float palette = 1.0f;
            if (((t->texpage >> 7) & 3) == 0) {
                const int cx = (t->clut & 63) * 16, cy = (t->clut >> 6) & 511;
                int top = 0;
                for (int e = 0; e < 16; ++e) {
                    const uint16_t c = vram[cy * 1024 + ((cx + e) & 1023)];
                    const int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31, m = r > g ? (r > b ? r : b) : (g > b ? g : b);
                    if (c && m > top) top = m;
                }
                palette = (float)top / 31.0f;
            }
            most = raw ? palette : palette * most * 2.0f;
        }
        if (!added && most < 0.749f) {
            memset(emission, 0, sizeof(float) * 3);
            return;
        }
        for (int a = 0; a < DDGI_FACE_STEPS; ++a)
            for (int b = 0; a + b < DDGI_FACE_STEPS; ++b) {
                const float w1 = ((float)a + 0.334f) / (float)DDGI_FACE_STEPS, w2 = ((float)b + 0.333f) / (float)DDGI_FACE_STEPS;
                const float bary[3] = {1.0f - w1 - w2, w1, w2};
                float vc[3], lit[3];
                for (int k = 0; k < 3; ++k)
                    vc[k] = (bary[0] * t->colour[0][k] + bary[1] * t->colour[1][k] + bary[2] * t->colour[2][k]) / 255.0f;
                if (textured) {
                    const float u = bary[0] * t->uv[0][0] + bary[1] * t->uv[1][0] + bary[2] * t->uv[2][0];
                    const float v = bary[0] * t->uv[0][1] + bary[1] * t->uv[1][1] + bary[2] * t->uv[2][1];
                    const uint16_t texel = ddgi_texel((int)u, (int)v, t->texpage, t->clut);
                    if (!texel) continue;
                    ddgi_colour5(texel, lit);
                    if (!raw)
                        for (int k = 0; k < 3; ++k) lit[k] *= vc[k] * 2.0f;
                } else {
                    memcpy(lit, vc, sizeof lit);
                }
                ++seen;
                if (added) {
                    for (int k = 0; k < 3; ++k) sum[k] += ddgi_linear(fminf(lit[k], 1.0f));
                    continue;
                }
                const float bright = fmaxf(lit[0], fmaxf(lit[1], lit[2]));
                const float x = fminf(1.0f, fmaxf(0.0f, (bright - 0.75f) / 0.2f)), share = x * x * (3.0f - 2.0f * x);
                if (share > 0.0f)
                    for (int k = 0; k < 3; ++k) glow[k] += ddgi_linear(fminf(lit[k], 1.0f)) * share;
            }
        for (int k = 0; k < 3; ++k)
            emission[k] = !seen ? 0.0f : added ? sum[k] / (float)seen * (abr == 3 ? 0.25f : 1.0f) : glow[k] / (float)seen;
    }
}

/* ddgi_emission_of kept by the face's picture: the same face is drawn again every frame. 0 for none. */
static int ddgi_emission(const GpuDdgiTriangle *t, float out[3]) {
    uint64_t key = 1469598103934665603ull;
    const uint8_t *bytes[4] = {(const uint8_t *)t->uv, (const uint8_t *)t->colour, (const uint8_t *)&t->clut,
                               (const uint8_t *)&t->texpage};
    const size_t sizes[4] = {sizeof t->uv, sizeof t->colour, sizeof t->clut, sizeof t->texpage};
    for (int part = 0; part < 4; ++part)
        for (size_t b = 0; b < sizes[part]; ++b) key = (key ^ bytes[part][b]) * 1099511628211ull;
    key = (key ^ t->flags) * 1099511628211ull;
    const uint32_t now = (uint32_t)s_frame_count;
    DdgiFace *face = &s_ddgi_faces[(key >> 7) & (DDGI_FACES - 1)];
    if (face->key != key || now - face->stamp > 600u) {
        face->key = key;
        face->stamp = now;
        ddgi_emission_of(t, face->emission);
    }
    memcpy(out, face->emission, sizeof face->emission);
    return ddgi_lum(out) > 0.01f;
}

/* Game thread: what each of the level's faces gives off under neutral light, read from VRAM as it stands. Its baked light
 * would make every texture near a bright corner glow. */
void gpu_ddgi_level_emission(const GpuDdgiTriangle *tris, int count, float (*emission)[3]) {
    for (int i = 0; i < count; ++i) {
        GpuDdgiTriangle neutral = tris[i];
        memset(neutral.colour, 128, sizeof neutral.colour);
        ddgi_emission_of(&neutral, emission[i]);
    }
}

#define DDGI_LOCAL_GROUPS 32

/* Each pose owns the object positions from its world draw, even when no packet reached the GPU. */
typedef struct {
    uint32_t pose;
    int count;
    GpuDdgiObject objects[GPU_DDGI_OBJECTS];
} DdgiObjectFrame;

static DdgiObjectFrame s_ddgi_objects[8];

void gpu_ddgi_note_objects(uint32_t pose, const GpuDdgiObject *objects, int count) {
    if (!pose || !ddgi_capturing()) return;
    DdgiObjectFrame *frame = &s_ddgi_objects[pose & 7u];
    frame->pose = pose;
    frame->count = objects && count > 0 && count <= GPU_DDGI_OBJECTS ? count : 0;
    if (frame->count) memcpy(frame->objects, objects, frame->count * sizeof *objects);
}

typedef struct {
    uint64_t identity;
    uint32_t animation, pose;
    GpuDdgiCard card;
} DdgiActorLook;

/* Only the game thread builds this transient list. Presentation takes a deep copy of the selected masks. */
#define DDGI_LOOK_WAYS 4
static DdgiActorLook s_ddgi_actor_masks[GPU_DDGI_CASTERS / 2][DDGI_LOOK_WAYS];
static GpuDdgiCard *s_ddgi_extra;
static int s_ddgi_extra_capacity;

typedef struct {
    const GpuDdgiCard *card, *drawn;
    float distance2;
    int ordinal;
    const float *source;
} DdgiCardRef;

static DdgiCardRef *s_ddgi_refs;
static int s_ddgi_ref_capacity;

typedef struct {
    int count, drawn;
    const GpuDdgiCard *original;
    DdgiCardRef *refs;
} DdgiLightingCards;

static const GpuDdgiCard *ddgi_light_card(const DdgiLightingCards *cards, int index) {
    return cards->refs ? cards->refs[index].card : &cards->original[index];
}

/* Keep returning animation frames when an actor crosses the view edge during a walk cycle. */
static const GpuDdgiCard *ddgi_actor_look(const GpuDdgiObject *obj, const GpuDdgiCard *drawn, uint32_t pose) {
    if (!obj->identity) return drawn;
    const uint64_t key = (obj->identity ^ ((uint64_t)obj->animation << 8)) * UINT64_C(11400714819323198485);
    DdgiActorLook *set = s_ddgi_actor_masks[(key >> 32) % (GPU_DDGI_CASTERS / 2)], *cached = set;
    for (int i = 0; i < DDGI_LOOK_WAYS; ++i) {
        DdgiActorLook *slot = set + i;
        if (slot->identity == obj->identity && slot->animation == obj->animation) {
            slot->pose = pose;
            return &slot->card;
        }
        if (!slot->identity || (cached->identity && pose - slot->pose > pose - cached->pose)) cached = slot;
    }
    if (!drawn || !drawn->native_mask.width) return drawn;
    cached->identity = obj->identity;
    cached->animation = obj->animation;
    cached->card = *drawn;
    cached->pose = pose;
    return &cached->card;
}

static GpuDdgiScene s_ddgi_scene_before;
static int s_ddgi_live_before;

void gpu_ddgi_forget_level(void) {
    memset(s_ddgi_objects, 0, sizeof s_ddgi_objects);
    memset(s_ddgi_actor_masks, 0, sizeof s_ddgi_actor_masks);
    memset(s_ddgi_faces, 0, sizeof s_ddgi_faces);
    memset(&s_ddgi_scene_before, 0, sizeof s_ddgi_scene_before);
    s_ddgi_live_before = 0;
    memset(s_ddgi_world_stamps, 0, sizeof s_ddgi_world_stamps);
    atomic_store(&s_ddgi_shadow_ready, 0);
    for (int slot = 0; slot < 8; ++slot) s_ddgi_moving[slot].pose = 0;
    if (++s_ddgi_epoch == 0) ++s_ddgi_epoch;
    for (int i = 0; i < 2; ++i) {
        s_ddgi_lists[i].pose = 0;
        s_ddgi_lists[i].count = s_ddgi_lists[i].card_count = 0;
    }
    s_ddgi_now = 0;
    s_ddgi_done = -1;
}

static float ddgi_distance2(const float a[3], const float b[3]) {
    const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
}

static void ddgi_object_cards(const DdgiList *list, const float eye[3], DdgiLightingCards *out) {
    const DdgiObjectFrame *frame = &s_ddgi_objects[list->pose & 7u];
    out->count = out->drawn = list->card_count;
    out->original = list->cards;
    out->refs = NULL;
    const int live = frame->pose == list->pose && list->epoch == s_ddgi_epoch ? frame->count : 0;
    if (out->drawn > INT32_MAX - live) return;
    if (out->drawn + live > s_ddgi_ref_capacity) {
        const int capacity = out->drawn + live;
        DdgiCardRef *grown = (DdgiCardRef *)realloc(s_ddgi_refs, (size_t)capacity * sizeof *grown);
        if (!grown) return;
        s_ddgi_refs = grown;
        s_ddgi_ref_capacity = capacity;
    }
    out->refs = s_ddgi_refs;
    for (int i = 0; i < out->drawn; ++i)
        out->refs[i] = (DdgiCardRef){&list->cards[i], &list->cards[i], 0.0f, i, NULL};
    if (!live) return;
    if (live > s_ddgi_extra_capacity) {
        const int capacity = (live + 31) & ~31;
        GpuDdgiCard *grown = (GpuDdgiCard *)realloc(s_ddgi_extra, (size_t)capacity * sizeof *grown);
        if (!grown) return;
        s_ddgi_extra = grown;
        s_ddgi_extra_capacity = capacity;
    }
    int extra = 0, actors = 0, shots = 0, items = 0, proxies = 0;
    for (int i = 0; i < frame->count; ++i) {
        const GpuDdgiObject *obj = &frame->objects[i];
        const int shot = obj->gain > 0.0f;
        int seen = -1;
        for (int j = 0; j < out->count; ++j)
            if (out->refs[j].card->identity == obj->identity) { seen = j; break; }
        if (seen >= out->drawn) continue;
        const GpuDdgiCard *drawn = seen >= 0 ? out->refs[seen].drawn : NULL;
        const float distance2 = ddgi_distance2(obj->centre, eye);
        if (shot && drawn) {
            /* Keep every animated layer's intensity but anchor all its light at the projectile. */
            for (int j = seen; j < out->drawn; ++j)
                if (out->refs[j].drawn->identity == obj->identity) out->refs[j].source = obj->centre;
            continue;
        }
        if (drawn && ddgi_distance2(obj->centre, drawn->centre) > 512.0f * 512.0f) continue;
        const GpuDdgiCard *look = obj->animation ? ddgi_actor_look(obj, drawn, list->pose) : drawn;
        GpuDdgiCard *card = &s_ddgi_extra[extra++];
        if (look) {
            *card = *look;
            card->muzzle_power = 0.0f;
        } else {
            memset(card, 0, sizeof *card);
            card->identity = obj->identity;
            card->contact = obj->contact;
            if (obj->animation) {
                /* No observed silhouette for this pose. Bound the soft volume by the actual sprite dimensions. */
                card->flags = 8 | 64;
                card->cover = 1.0f;
                card->bounds[0] = card->box[0] = 0.12f;
                card->bounds[1] = card->box[1] = 0.05f;
                card->bounds[2] = card->box[2] = 0.88f;
                card->bounds[3] = card->box[3] = 0.95f;
                ++proxies;
            } else {
                card->uv[0] = obj->u; card->uv[1] = obj->v;
                card->uv[2] = obj->u + obj->width - 1; card->uv[3] = obj->v + obj->height - 1;
                card->texpage = obj->texpage;
                card->clut = obj->clut;
                card->colour[0] = card->colour[1] = card->colour[2] = 128;
                card->flags = shot ? 17 : 1;
                card->light = obj->gain;
                ddgi_card_look(card, 1, !shot);
            }
        }
        if (drawn) {
            card->muzzle_power = drawn->muzzle_power;
            memcpy(card->muzzle, drawn->muzzle, sizeof card->muzzle);
        } else if (obj->muzzle_power > 0.0f) {
            card->muzzle_power = obj->muzzle_power;
            memcpy(card->muzzle, obj->centre, sizeof card->muzzle);
            card->muzzle[0] -= 0.8f * obj->half_width * obj->axis[1];
            card->muzzle[2] += 0.8f * obj->half_width * obj->axis[0];
        }
        if (!drawn) {
            card->flags |= 32;
            card->depth = sqrtf(distance2);
            if (shot) ++shots;
            else if (obj->animation) ++actors;
            else ++items;
        } else {
            card->depth = drawn->depth;
            card->flags &= ~32;
        }
        memcpy(card->centre, obj->centre, sizeof card->centre);
        memcpy(card->contact_axis, obj->axis, sizeof card->contact_axis);
        const float side_x = obj->axis[0], side_z = obj->axis[1];
        const float length = hypotf(side_x, side_z);
        card->across[0] = obj->half_width * (length > 0.8f ? side_x / length : 1.0f);
        card->across[1] = 0.0f;
        card->across[2] = obj->half_width * (length > 0.8f ? side_z / length : 0.0f);
        card->down[0] = card->down[2] = 0.0f;
        card->down[1] = obj->half_height;
        if (drawn) out->refs[seen].card = card;
        else {
            out->refs[out->count] = (DdgiCardRef){card, NULL, 0.0f, out->count, NULL};
            ++out->count;
        }
    }
    if (ddgi_logging() && list->pose % 60u == 0)
        fprintf(stderr, "lighting: pose %u live %d offscreen actors %d items %d shots %d proxies %d\n",
                list->pose, frame->count, actors, items, shots, proxies);
}

static int ddgi_card_order(const void *left, const void *right) {
    const DdgiCardRef *a = (const DdgiCardRef *)left, *b = (const DdgiCardRef *)right;
    if (a->distance2 != b->distance2) return a->distance2 < b->distance2 ? -1 : 1;
    return a->ordinal - b->ordinal;
}

/* Receiver geometry always comes from the displayed card, including a cropped fallback mask. */
static void ddgi_receiver(GpuDdgiScene *scene, GpuDdgiCaster *caster, const GpuDdgiCard *drawn) {
    if (!drawn) return;
    GpuDdgiReceiver *receiver = &caster->receiver;
    const float *across = drawn->across, *down = drawn->down;
    const float aa = across[0]*across[0]+across[1]*across[1]+across[2]*across[2];
    const float ab = across[0]*down[0]+across[1]*down[1]+across[2]*down[2];
    const float bb = down[0]*down[0]+down[1]*down[1]+down[2]*down[2];
    const float det = aa*bb - ab*ab;
    if (!(det > 1e-6f*aa*bb)) return;
    const GpuDdgiNativeMask *native = &drawn->native_mask;
    const int words = psx_ddgi_native_stride(native->width) * native->height;
    const int reserved = (GPU_DDGI_CASTERS - scene->casters - 1) * 2 * GPU_DDGI_MASK_ROWS;
    const int valid = native->width > 0 && native->height > 0 && words <= GPU_DDGI_NATIVE_MASK_WORDS;
    const int shared = valid && caster->mask_width == native->width && caster->mask_height == native->height &&
        !memcmp(scene->mask_data + caster->mask_offset, native->bits, (size_t)words * sizeof *native->bits);
    const int exact = shared || (valid && scene->mask_words + words + reserved <= GPU_DDGI_SCENE_MASK_WORDS);
    const float du = exact ? 1.0f : drawn->box[2] - drawn->box[0];
    const float dv = exact ? 1.0f : drawn->box[3] - drawn->box[1];
    if (!(du > 0.0f && dv > 0.0f)) return;
    receiver->depth = drawn->depth;
    const float u = exact ? 0.0f : drawn->box[0] + drawn->box[2] - 1.0f;
    const float v = exact ? 0.0f : drawn->box[1] + drawn->box[3] - 1.0f;
    /* Invert the drawn basis, including tilted or non-orthogonal cards, before cropping to the stored mask. */
    for (int axis = 0; axis < 3; ++axis) {
        receiver->centre[axis] = drawn->centre[axis] + across[axis]*u + down[axis]*v;
        receiver->to_u[axis] = 0.5f * (bb*across[axis] - ab*down[axis]) / (det*du);
        receiver->to_v[axis] = 0.5f * (aa*down[axis] - ab*across[axis]) / (det*dv);
    }
    receiver->mask_width = exact ? native->width : 32;
    receiver->mask_height = exact ? native->height : GPU_DDGI_MASK_ROWS;
    const int count = exact ? words : GPU_DDGI_MASK_ROWS;
    const uint32_t *mask = exact ? native->bits : drawn->mask;
    receiver->mask_offset = caster->mask_offset;
    if (shared || (!exact && caster->mask_width == 32 && caster->mask_height == GPU_DDGI_MASK_ROWS &&
        !memcmp(scene->mask_data + caster->mask_offset, mask, (size_t)count * sizeof *mask))) return;
    receiver->mask_offset = scene->mask_words;
    memcpy(scene->mask_data + scene->mask_words, mask, (size_t)count * sizeof *mask);
    scene->mask_words += count;
}

static void ddgi_scene_casters(const DdgiLightingCards *objects, const float eye[3], GpuDdgiScene *scene) {
    /* The lamp passes use draw order, so only sort after they finish. */
    if (objects->refs && objects->count > 1) {
        for (int i = 0; i < objects->count; ++i)
            objects->refs[i].distance2 = ddgi_distance2(objects->refs[i].card->centre, eye);
        qsort(objects->refs, objects->count, sizeof *objects->refs, ddgi_card_order);
    }
    int used[GPU_DDGI_CASTERS] = {0};
    /* In a crowd reserve half the slots for drawn receivers, then fill every spare slot by world distance. */
    const int reserve = objects->refs && objects->count > GPU_DDGI_CASTERS && objects->drawn < objects->count;
    int visible_end = 0;
    for (int pass = reserve ? 0 : 1; pass < 2; ++pass) {
      for (int n = 0; n < objects->count && scene->casters < GPU_DDGI_CASTERS; ++n) {
        if (pass == 0) {
            if (scene->casters == GPU_DDGI_CASTERS / 2) break;
            visible_end = n + 1;
            if (!objects->refs[n].drawn) continue;
        } else if (n < visible_end && objects->refs[n].drawn) continue;
        const GpuDdgiCard *card = ddgi_light_card(objects, n);
        if (card->flags & 20) continue;
        const GpuDdgiNativeMask *native = &card->native_mask;
        const int native_words = psx_ddgi_native_stride(native->width) * native->height;
        const int native_valid = native->width > 0 && native->height > 0 && native_words <= GPU_DDGI_NATIVE_MASK_WORDS;
        const int native_kept = native_valid && scene->mask_words + native_words +
            (2 * (GPU_DDGI_CASTERS - scene->casters) - 1) * GPU_DDGI_MASK_ROWS <= GPU_DDGI_SCENE_MASK_WORDS;
        const float *bounds = native_kept ? native->bounds : card->bounds;
        const float coverage = psx_ddgi_caster_coverage(card, native_kept);
        if (coverage < 0.02f || bounds[2] <= bounds[0] || bounds[3] <= bounds[1])
            continue;
        /* No shadow from a glow: an added picture bright or nearly all blended, or a white flash. A drone's bright frame (0.71)
         * keeps its shadow, so do mission 2's fliers: added a quarter, half their texels blended, under 0.33 bright. */
        float shown[3];
        for (int k = 0; k < 3; ++k) shown[k] = card->texels[k] * ((card->flags & 2) ? 1.0f : card->colour[k] * 2.0f / 255.0f);
        const int abr = (card->texpage >> 5) & 3, added = (card->flags & 1) && (abr == 1 || abr == 3);
        if ((added && (card->blended > 0.8f || ddgi_lum(shown) > 0.6f)) || ddgi_lum(shown) > 0.9f) continue;
        const float x0 = 2.0f * bounds[0] - 1.0f, x1 = 2.0f * bounds[2] - 1.0f;
        const float y0 = 2.0f * bounds[1] - 1.0f, y1 = 2.0f * bounds[3] - 1.0f;
        const float wide = sqrtf(card->across[0] * card->across[0] + card->across[1] * card->across[1] +
                                 card->across[2] * card->across[2]);
        const float tall = sqrtf(card->down[0] * card->down[0] + card->down[1] * card->down[1] + card->down[2] * card->down[2]);
        GpuDdgiCaster *c = &scene->caster[scene->casters];
        for (int a = 0; a < 3; ++a)
            c->centre[a] = card->centre[a] + card->across[a] * (x0 + x1) * 0.5f + card->down[a] * (y0 + y1) * 0.5f;
        /* A body is narrower through than the picture is wide. */
        c->across = wide * (x1 - x0) * 0.5f * 0.7f;
        c->tall = tall * (y1 - y0) * 0.5f * 0.95f;
        if (c->tall < 30.0f || c->across < 15.0f || ddgi_distance2(c->centre, eye) > 20000.0f * 20000.0f) continue;
        c->depth = card->depth;
        memcpy(c->anchor, card->centre, sizeof c->anchor);
        c->identity = card->identity;
        psx_ddgi_box_picture(card, wide, tall, c->picture, &c->half_width, &c->half_height);
        if (native_kept) {
            memcpy(c->picture, card->centre, sizeof c->picture);
            c->half_width = wide;
            c->half_height = tall;
        }
        const float level = sqrtf(card->across[0] * card->across[0] + card->across[2] * card->across[2]);
        c->side[0] = level > 1e-3f ? card->across[0] / level : 1.0f;
        c->side[1] = level > 1e-3f ? card->across[2] / level : 0.0f;
        c->offscreen = (card->flags & 64) ? 2 : (card->flags & 32) != 0;
        memcpy(c->contact_axis, c->side, sizeof c->side);
        c->contact = card->contact;
        if (c->contact == GPU_DDGI_CONTACT_BODY || c->contact == GPU_DDGI_CONTACT_FLYER) {
            const float x = card->contact_axis[0], z = card->contact_axis[1];
            const float length2 = x * x + z * z;
            if (length2 < 0.81f || length2 > 1.21f ||
                (c->contact == GPU_DDGI_CONTACT_BODY && wide * (x1 - x0) < 1.25f * tall * (y1 - y0))) {
                c->contact = GPU_DDGI_CONTACT_ROUND;
            } else {
                memcpy(c->contact_axis, card->contact_axis, sizeof c->contact_axis);
            }
        }
        memcpy(c->mask, card->mask, sizeof c->mask);
        c->mask_offset = scene->mask_words;
        c->mask_width = native_kept ? native->width : 32;
        c->mask_height = native_kept ? native->height : GPU_DDGI_MASK_ROWS;
        const int words = native_kept ? native_words : GPU_DDGI_MASK_ROWS;
        memcpy(scene->mask_data + scene->mask_words, native_kept ? native->bits : c->mask, (size_t)words * sizeof(uint32_t));
        scene->mask_words += words;
        scene->native_masks += native_kept;
        ddgi_receiver(scene, c, objects->refs ? objects->refs[n].drawn : card);
        c->previous = -1;
        float best = fmaxf(200.0f, 1.5f * c->across);
        best *= best;
        for (int p = 0; p < s_ddgi_scene_before.casters; ++p) {
            if (c->identity != s_ddgi_scene_before.caster[p].identity) continue;
            const float d2 = ddgi_distance2(c->centre, s_ddgi_scene_before.caster[p].centre);
            if (!used[p] && d2 < best) {
                best = d2;
                c->previous = p;
            }
        }
        /* An animation's frames differ in size: the shape follows them slowly, the place at once. */
        if (c->previous >= 0) {
            const GpuDdgiCaster *was = &s_ddgi_scene_before.caster[c->previous];
            used[c->previous] = 1;
            c->across = 0.65f * was->across + 0.35f * c->across;
            c->tall = 0.65f * was->tall + 0.35f * c->tall;
        }
        ++scene->casters;
      }
    }
}

/* The muzzle's light: along the ray through the glow's middle, a short way in front of the camera. */
#define DDGI_MUZZLE_DEPTH 260.0f
#define DDGI_MUZZLE_POWER 60000.0f

static void ddgi_scene_dynamic_lamps(const DdgiList *list, const DdgiLightingCards *objects, const GteCameraPose *camera, const float eye[3], GpuDdgiScene *scene) {
    typedef struct {
        float place[3], colour[3], power, area, priority;
        uint64_t identity;
    } Group;
    static Group *storage;
    static size_t capacity;
    Group small[DDGI_LOCAL_GROUPS], *groups = small;
    size_t limit = DDGI_LOCAL_GROUPS;
    const size_t needed = (size_t)objects->count + 1u;
    if (needed > limit) {
        if (needed > capacity) {
            Group *grown = (Group *)realloc(storage, needed * sizeof *grown);
            if (grown) { storage = grown; capacity = needed; }
        }
        if (capacity > limit) { groups = storage; limit = capacity; }
    }
    int count = 0;
    if (list->flash_strength > 40.0f && camera->focal && camera->squash_num > 0 && camera->squash_den > 0) {
        const double fx = (double)camera->focal * camera->squash_num / camera->squash_den, fy = camera->focal;
        const double c[3] = {(list->flash_place[0] / list->flash_strength - camera->centre_x16 / 65536.0) / fx * DDGI_MUZZLE_DEPTH,
                             (list->flash_place[1] / list->flash_strength - camera->centre_y16 / 65536.0) / fy * DDGI_MUZZLE_DEPTH,
                             DDGI_MUZZLE_DEPTH};
        Group *g = &groups[count++];
        memset(g, 0, sizeof *g);
        g->power = DDGI_MUZZLE_POWER * fminf(1.0f, list->flash_strength / 150.0f);
        g->area = list->flash_strength;
        float back[3][3];
        psx_ddgi_pose_back(camera->rotation, back);
        for (int a = 0; a < 3; ++a) {
            double v = 0.0;
            for (int r = 0; r < 3; ++r) v += back[r][a] * (c[r] - camera->translation[r]);
            g->place[a] = (float)(v + camera->offset[a]) * g->power;
            g->colour[a] = list->flash_colour[a];
        }
    }
    for (int i = 0; i < objects->count; ++i) {
        const GpuDdgiCard *card = ddgi_light_card(objects, i);
        const int abr = (card->texpage >> 5) & 3;
        if (card->light <= 0.0f || (card->flags & 12) || !(card->flags & 1) || (abr != 1 && abr != 3)) continue;
        if (card->cover < 0.02f || card->blended < 0.3f) continue;
        float lit[3], shown[3];
        for (int k = 0; k < 3; ++k) {
            shown[k] = fminf(card->texels[k] * ((card->flags & 2) ? 1.0f : card->colour[k] * 2.0f / 255.0f), 1.0f);
            lit[k] = ddgi_linear(shown[k]);
        }
        const float wide = sqrtf(card->across[0] * card->across[0] + card->across[1] * card->across[1] +
                                 card->across[2] * card->across[2]);
        const float tall = sqrtf(card->down[0] * card->down[0] + card->down[1] * card->down[1] + card->down[2] * card->down[2]);
        /* Added pictures add up as the screen shows them: a blast of many faint layers lights as brightly as it looks. */
        const float area = 4.0f * wide * tall * card->cover,
                    power = 0.75f * ddgi_lum(shown) * (abr == 3 ? 0.25f : 1.0f) * area * card->light;
        if (power < 1.0f) continue;
        Group *g = NULL;
        for (int k = 0; k < count; ++k) {
            if (card->identity != groups[k].identity) continue;
            float place[3];
            for (int a = 0; a < 3; ++a) place[a] = groups[k].place[a] / groups[k].power;
            if (card->identity || ddgi_distance2(place, card->centre) < 400.0f * 400.0f) {
                g = &groups[k];
                break;
            }
        }
        if (!g) {
            if ((size_t)count == limit) continue;
            g = &groups[count++];
            memset(g, 0, sizeof *g);
            g->identity = card->identity;
        }
        const float *source = objects->refs && objects->refs[i].source ? objects->refs[i].source : card->centre;
        for (int a = 0; a < 3; ++a) {
            g->place[a] += source[a] * power;
            g->colour[a] += lit[a] * area;
        }
        g->power += power;
        g->area += area;
    }
    int used[GPU_DDGI_LAMPS] = {0};
    const int crowded = count > GPU_DDGI_DYNAMIC_LAMPS && scene->tick_hz &&
        scene->epoch == s_ddgi_scene_before.epoch && scene->tick_hz == s_ddgi_scene_before.tick_hz &&
        scene->tick - s_ddgi_scene_before.tick <= 2u;
    for (int k = 0; k < count; ++k) {
        Group *g = &groups[k];
        float place[3];
        for (int a = 0; a < 3; ++a) place[a] = g->place[a] / g->power;
        g->priority = g->power / (ddgi_distance2(place, eye) + 1000.0f * 1000.0f);
        /* Bias selection only. Crossing the eighth-place boundary must not modulate the light itself. */
        if (crowded && g->identity) for (int p = 0; p < s_ddgi_live_before; ++p) {
            const GpuDdgiLamp *was = &s_ddgi_scene_before.lamp[p];
            if (was->identity == g->identity &&
                ddgi_distance2(place, was->position) < 1200.0f * 1200.0f) {
                g->priority *= 1.125f;
                break;
            }
        }
    }
    if (ddgi_logging()) {
        static int maximum_groups;
        if (count > maximum_groups) {
            maximum_groups = count;
            fprintf(stderr, "lighting: %d simultaneous light groups (capacity %d)\n", count, GPU_DDGI_DYNAMIC_LAMPS);
        }
    }
    for (int taken = 0; taken < GPU_DDGI_DYNAMIC_LAMPS && scene->lamps < GPU_DDGI_LAMPS; ++taken) {
        int best = -1;
        float best_score = 0.0f;
        for (int k = 0; k < count; ++k) {
            const float s = groups[k].priority;
            if (s > best_score) {
                best_score = s;
                best = k;
            }
        }
        if (best < 0) break;
        Group *g = &groups[best];
        GpuDdgiLamp *lamp = &scene->lamp[scene->lamps++];
        memset(lamp, 0, sizeof *lamp);
        for (int a = 0; a < 3; ++a) {
            lamp->position[a] = g->place[a] / g->power;
            lamp->colour[a] = g->colour[a] / fmaxf(g->area, 1e-6f);
        }
        /* A camera-relative displacement can move a shot or impact through a thin wall. */
        lamp->power = g->power;
        lamp->identity = g->identity;
        lamp->size = fminf(3000.0f, 600.0f + 12.0f * sqrtf(g->power));
        lamp->dynamic = 1;
        lamp->weight = 1.0f;
        lamp->previous = -1;
        float nearest = 1200.0f * 1200.0f;
        for (int p = 0; p < s_ddgi_scene_before.lamps; ++p) {
            const GpuDdgiLamp *was = &s_ddgi_scene_before.lamp[p];
            const float d2 = ddgi_distance2(was->position, lamp->position);
            if (was->dynamic && was->identity == lamp->identity && !used[p] && d2 < nearest) {
                nearest = d2;
                lamp->previous = p;
            }
        }
        if (lamp->previous >= 0) used[lamp->previous] = 1;
        g->priority = 0.0f;
    }
    /* A repeated tick can leave a fading lamp at full weight. Only the live prefix gets priority. */
    s_ddgi_live_before = scene->lamps;
    /* A shot gone this frame leaves its light a moment longer: no flicker between its packets. */
    const float decay = scene->tick_hz && scene->epoch == s_ddgi_scene_before.epoch && scene->tick_hz == s_ddgi_scene_before.tick_hz
        ? exp2f(-(float)(scene->tick - s_ddgi_scene_before.tick) * 60.0f / (float)scene->tick_hz) : 0.5f;
    for (int p = 0; p < s_ddgi_scene_before.lamps && scene->lamps < GPU_DDGI_DYNAMIC_LAMPS; ++p) {
        const GpuDdgiLamp *was = &s_ddgi_scene_before.lamp[p];
        if (!was->dynamic || used[p] || was->weight < 0.3f) continue;
        GpuDdgiLamp *lamp = &scene->lamp[scene->lamps++];
        *lamp = *was;
        lamp->previous = p;
        lamp->weight = was->weight * decay;
    }
}

/* Keep the muzzle flashes outside the impact groups and their history. */
static void ddgi_scene_muzzles(const DdgiLightingCards *objects, const float eye[3], GpuDdgiScene *scene) {
    const int capacity = GPU_DDGI_MUZZLE_LAMPS;
    float scores[GPU_DDGI_MUZZLE_LAMPS];
    for (int i = 0; i < objects->count; ++i) {
        const GpuDdgiCard *card = ddgi_light_card(objects, i);
        if (card->muzzle_power <= 0.0f || card->cover <= 0.0f) continue;
        const float distance2 = ddgi_distance2(card->muzzle, eye);
        const float score = card->muzzle_power / (distance2 + 1000.0f * 1000.0f);
        int slot = scene->muzzles;
        if (slot == capacity) {
            --slot;
            if (score <= scores[slot]) continue;
        } else {
            ++scene->muzzles;
        }
        while (slot > 0 && score > scores[slot - 1]) {
            scores[slot] = scores[slot - 1];
            scene->muzzle[slot] = scene->muzzle[slot - 1];
            --slot;
        }
        scores[slot] = score;
        GpuDdgiLamp *lamp = &scene->muzzle[slot];
        *lamp = (GpuDdgiLamp){
            /* The first impact frame's sampled colour, normalized in linear RGB. */
            .colour = {0.061f, 0.864f, 1.0f},
            .power = 4.0f * card->muzzle_power,
            .size = fminf(3000.0f, 600.0f + 12.0f * sqrtf(card->muzzle_power)),
            .weight = 1.0f,
            .dynamic = 1,
            .previous = -1,
        };
        memcpy(lamp->position, card->muzzle, sizeof lamp->position);
    }
}

int gpu_ddgi_scene(uint32_t pose, GpuDdgiScene *scene) {
    const DdgiList *list = NULL;
    for (int i = 0; i < 2; ++i)
        if (pose && s_ddgi_lists[i].pose == pose) list = &s_ddgi_lists[i];
    GteCameraPose camera;
    if (!list || !scene || !gte_pose_get(pose, &camera)) return 0;
    memset(scene, 0, sizeof *scene);
    scene->pose = pose;
    scene->epoch = list->epoch;
    scene->tick = list->tick;
    scene->tick_hz = list->tick_hz;
    scene->replaces_blobs = list->replaces_blobs;
    scene->contact_shadows = list->contact_shadows;
    scene->before = s_ddgi_scene_before.pose;
    float eye[3], back[3][3];
    psx_ddgi_pose_back(camera.rotation, back);
    for (int a = 0; a < 3; ++a) {
        double v = 0.0;
        for (int r = 0; r < 3; ++r) v -= back[r][a] * camera.translation[r];
        eye[a] = (float)(v + camera.offset[a]);
    }
    DdgiLightingCards objects;
    ddgi_object_cards(list, eye, &objects);
    ddgi_scene_dynamic_lamps(list, &objects, &camera, eye, scene);
    ddgi_scene_muzzles(&objects, eye, scene);
    ddgi_scene_casters(&objects, eye, scene);
    s_ddgi_scene_before = *scene;
    if (ddgi_logging() && s_ddgi_stats.frames % 60u == 2u) {
        fprintf(stderr, "ddgi scene: pose %u cards %d casters %d dynamic lamps %d flash %.0f\n", pose, list->card_count,
                scene->casters, scene->lamps, list->flash_strength);
    }
    return 1;
}

/* With dynamic shadows the game's blob is not drawn: 1 to leave the sprite out. */
static int ddgi_blob_hidden(const WsTag *tag) {
    return s_ddgi_shadowing && s_ddgi_hide_blobs && s_ddgi_lists[s_ddgi_now].pose &&
           s_ddgi_lists[s_ddgi_now].replaces_blobs && tag && tag->shadow;
}
