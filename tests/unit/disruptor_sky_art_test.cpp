#include "game/render/sky_art.h"
#include "game/render/sky_grower.h"
#include "game/render/dynamic_sky.h"
#include "game/render/jupiter_tower_atlas.h"
#include "game_host.h"
#include "gpu.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <webp/decode.h>

namespace {
int vram_reads = 0;
int uploads = 0;
}

extern "C" const uint16_t *gpu_get_vram(void) { ++vram_reads; return nullptr; }
extern "C" void gpu_sky_look(int, int) { ++uploads; }
extern "C" void gpu_sky_extension(int, int, int, const uint8_t *) { ++uploads; }
extern "C" const unsigned char disruptor_sky_orbit_earth[];
extern "C" const size_t disruptor_sky_orbit_earth_size;

int main() {
    if (sky_atmosphere_profile(0) ||
        sky_atmosphere_profile(8)->celestial || sky_atmosphere_profile(9)->celestial ||
        sky_atmosphere_profile(15)->celestial || sky_atmosphere_profile(5)->celestial != 2 ||
        sky_atmosphere_profile(14)->celestial != 2 || sky_atmosphere_profile(2)->tiled ||
        !sky_atmosphere_profile(8)->tiled) return 1;
    const SkyAtmosphereProfile *chemical = sky_atmosphere_profile(2);
    if (chemical->haze_low <= 0.f || chemical->haze_high <= chemical->haze_low || chemical->haze_high > 1.f ||
        chemical->haze_rows <= 2.f || chemical->horizon[0] != 22.f / 31.f ||
        chemical->horizon[1] != 19.f / 31.f || chemical->horizon[2] != 6.f / 31.f) return 1;
    const SkyAtmosphereProfile *mars = sky_atmosphere_profile(6);
    if (!mars->tiled || mars->celestial != 1 || mars->medium != SKY_ATMOSPHERE_MARTIAN_DUST ||
        mars->horizon[0] != 24.f / 31.f || mars->horizon[1] != 9.f / 31.f || mars->horizon[2] != 5.f / 31.f ||
        mars->zenith[0] >= mars->horizon[0] || mars->blend_to <= mars->blend_from) return 1;
    const SkyAtmosphereProfile *rooftops = sky_atmosphere_profile(3);
    if (rooftops->medium != SKY_ATMOSPHERE_ROOFTOPS_FRONT || rooftops->tiled || rooftops->celestial != 1 ||
        rooftops->horizon[0] != 15.f / 31.f || rooftops->horizon[1] != 15.f / 31.f ||
        rooftops->horizon[2] != 18.f / 31.f) return 1;
    const SkyAtmosphereProfile *jupiter = sky_atmosphere_profile(4);
    if (!jupiter->tiled || jupiter->medium != SKY_ATMOSPHERE_JUPITER_STREAMS || jupiter->celestial != 1 ||
        jupiter->horizon[0] != 23.f / 31.f || jupiter->horizon[1] != 18.f / 31.f ||
        jupiter->horizon[2] != 21.f / 31.f || jupiter->zenith[2] >= jupiter->horizon[2]) return 1;
    std::array<unsigned char, SKY_VEIL_SIDE * SKY_VEIL_SIDE> veil{};
    const float overhead[] = {0.f, -1.f, 0.f};
    const auto transmission = [&](uint32_t tick) {
        return sky_transmission(sky_surface(4), veil.data(), overhead, jupiter->upper_scale, tick);
    };
    if (transmission(0) != 1.f) return 1;
    // At overhead and phase zero, the four corners of the repeating field have equal weight.
    veil.back() = 255;
    if (fabsf(transmission(0) - .915f) > 1e-5f || transmission(0) != transmission(SKY_ATMOSPHERE_CYCLE) ||
        fabsf(transmission(UINT32_MAX) - transmission(0)) > .002f || transmission(SKY_ATMOSPHERE_CYCLE / 2) != 1.f)
        return 1;
    veil.fill(255);
    if (fabsf(transmission(1234) - .66f) > 1e-5f) return 1;
    for (int level = -1; level <= 16; ++level) {
        const auto *sky = sky_atmosphere_profile(level);
        const auto *surface = sky_surface(level);
        if (!!sky != !!surface) return 1;
        if (!surface) continue;
        const float dim = sky_transmission(surface, veil.data(), overhead, sky->upper_scale, UINT32_MAX);
        if (!(dim >= .65f && dim <= 1.f && surface->fill[3] > 0.f && surface->fill[3] <= .1f)) return 1;
    }
    const int32_t corridor[] = {2576, 2724, 1760}, other_floor[] = {2576, 3200, 1760};
    if (!jupiter_window_deck(corridor) || jupiter_window_deck(other_floor)) return 1;
    const SkyAtmosphereProfile *triton = sky_atmosphere_profile(5);
    if (triton->medium != SKY_ATMOSPHERE_TRITON_NITROGEN || triton->tiled || triton->celestial != 2 ||
        triton->horizon[0] != 4.f / 31.f || triton->horizon[1] != 5.f / 31.f || triton->horizon[2] != 6.f / 31.f ||
        triton->zenith[2] >= triton->horizon[2] || triton->lower_cover >= .43f || triton->upper_cover >= .53f) return 1;
    const SkyAtmosphereProfile *antarctica = sky_atmosphere_profile(8);
    if (antarctica->medium != SKY_ATMOSPHERE_ANTARCTIC_WIND || !antarctica->tiled || antarctica->celestial ||
        antarctica->horizon[0] != .61f || antarctica->horizon[1] != .66f || antarctica->horizon[2] != .83f ||
        antarctica->blend_from != 20.f || antarctica->blend_to != 57.f) return 1;
    const SkyAtmosphereProfile *orbit = sky_atmosphere_profile(11);
    int orbit_width = 0, orbit_height = 0;
    if (!orbit || orbit->medium != SKY_ATMOSPHERE_ORBIT_EARTH || !orbit->tiled || orbit->celestial ||
        !WebPGetInfo(disruptor_sky_orbit_earth, disruptor_sky_orbit_earth_size, &orbit_width, &orbit_height) ||
        orbit_width != 4096 || orbit_height != 2048 ||
        sky_orbit_phase(SKY_ORBIT_CYCLE-1, SKY_ORBIT_CYCLE, 1.f) != 1.f ||
        sky_orbit_phase(SKY_ORBIT_CYCLE, SKY_ORBIT_CYCLE, 1.f) != 0.f) return 1;
    const SkyAtmosphereProfile *dream = sky_atmosphere_profile(12);
    if (!dream || dream->medium != SKY_ATMOSPHERE_DREAM_STORM || !dream->tiled || dream->celestial ||
        dream->haze_rows != 0.f || dream->lit[0] <= dream->lit[1] ||
        sky_dream_phase(SKY_DREAM_CYCLE-1, SKY_DREAM_CYCLE, 1.f) != 1.f ||
        sky_dream_phase(SKY_DREAM_CYCLE, SKY_DREAM_CYCLE, 1.f) != 0.f ||
        sky_dream_phase(0, 60, 1.f) != 16.f*sky_atmosphere_phase(0, 60, 1.f)) return 1;
    const SkyAtmosphereProfile *prison = sky_atmosphere_profile(14);
    if (!prison || prison->medium != SKY_ATMOSPHERE_MOONLIT_MOUNTAINS || !prison->tiled || prison->celestial != 2 ||
        prison->silhouette != 2 || prison->zenith[2] >= prison->horizon[2] || prison->lit[2] <= prison->lit[0]) return 1;
    const SkyAtmosphereProfile *fortress = sky_atmosphere_profile(15);
    if (!fortress || fortress->medium != SKY_ATMOSPHERE_FORTRESS_STORM || !fortress->tiled || fortress->celestial ||
        fortress->silhouette != 1 || fortress->zenith[2] >= fortress->horizon[2] || fortress->lit[1] <= fortress->lit[0]) return 1;
    for (const int level : {1, 2, 9})
        if (sky_atmosphere_profile(level)->medium != SKY_ATMOSPHERE_CLOUDS) return 1;
    for (const int level : {1, 3, 4, 5, 6, 8, 9, 14, 15}) {
        const SkyAtmosphereProfile *profile = sky_atmosphere_profile(level);
        if (profile->haze_low != 0.f || profile->haze_high != 0.f || profile->haze_rows != 0.f) return 1;
    }
    if (sky_atmosphere_elapsed(UINT32_MAX, 0) != 1 || sky_atmosphere_elapsed(1000, 30) != -1 ||
        sky_atmosphere_phase(65535, 65536, 1.f) != 1.f || sky_atmosphere_phase(UINT32_MAX, 0, 1.f) != 1.f ||
        sky_atmosphere_phase(0, 240, 0.f) != (240.f / static_cast<float>(SKY_ATMOSPHERE_CYCLE))) return 1;
    const SkyAtmosphereKey factory{1, -1, 2, 2, 1000};
    const SkyAtmosphereKey tiled{-1, 0, 2, 8, 1000};
    if (!sky_atmosphere_interpolates(factory, {2, -1, 2, 2, 999}) ||
        sky_atmosphere_interpolates(factory, {-1, -1, 2, 2, 999}) ||
        sky_atmosphere_interpolates(factory, {2, -2, 2, 2, 999}) ||
        sky_atmosphere_interpolates(factory, {2, -1, 1, 2, 999}) ||
        sky_atmosphere_interpolates(factory, {2, -1, 2, 3, 999}) ||
        sky_atmosphere_interpolates(factory, {2, -1, 2, 2, 700}) ||
        !sky_atmosphere_interpolates(tiled, {-1, 0, 2, 8, 999})) return 1;
    if (!psx_game_enhanced_skyboxes()) return 1;
    disruptor::sky_grower::configure(false);
    disruptor::sky_panorama::Cells cells;
    cells.rows = 1;
    cells.columns = 20;
    cells.tall = 60;
    disruptor::sky_grower::look(cells, 0, 0, true, 0);
    if (psx_game_enhanced_skyboxes() || vram_reads || uploads) {
        std::cerr << "Original skies must not read VRAM to prepare or upload an extension.\n";
        return 1;
    }
    disruptor::sky_panorama::Picture picture;
    picture.width = 1280;
    picture.height = 240;
    constexpr std::array<uint64_t, 8> skies = {
        0xC9D53ACFE66EB10Bull, 0xA6A30DE71D65100Dull, 0xD45C4422C609AD02ull, 0xCF2A5D8F606B29ACull,
        0x30776B002F9D32F5ull, 0x705B8BFA188C1BE0ull, 0x4CAEF66DF7CE8E2Dull, 0x5229C04BF1EB164Dull,
    };
    for (const uint64_t hash : skies) {
        picture.hash = hash;
        const auto art = disruptor::sky_art::find(picture, 140);
        if (!art || art->width != 1280 || art->rows > 512 || art->band < 0 || art->band >= art->rows ||
            art->indices.size() != 1280u * static_cast<size_t>(art->rows) ||
            !disruptor::sky_art::find(picture, art->rows - art->band) ||
            disruptor::sky_art::find(picture, art->rows - art->band + 1)) {
            std::cerr << "A prepared sky must cover the full look-up range and contain every palette index it uploads.\n";
            return 1;
        }
        size_t bytes = 0;
        int kind = -1;
        const int expected = hash == 0x4CAEF66DF7CE8E2Dull ? PSX_SKY_ATLAS_RGBA_UPPER :
            hash == 0xD45C4422C609AD02ull ? PSX_SKY_ATLAS_JUPITER_TOWERS : PSX_SKY_ATLAS_INDEXED;
        const auto *overlay = psx_game_sky_overlay(art->width, art->rows, art->band, art->indices.data(), &bytes, &kind);
        if (kind != expected || (overlay != nullptr) != (expected != PSX_SKY_ATLAS_INDEXED) ||
            (bytes != 0) != (overlay != nullptr)) return 1;
        if (kind == PSX_SKY_ATLAS_JUPITER_TOWERS) {
            int width = 0, height = 0;
            std::unique_ptr<uint8_t, decltype(&WebPFree)> decoded(WebPDecodeRGBA(overlay, bytes, &width, &height), WebPFree);
            const size_t size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
            const auto valid = [&] {
                return psx_jupiter_tower_atlas_valid(decoded.get(), size, width * 4, width, height, art->indices.data(),
                                                    art->width, art->rows, art->band) != 0;
            };
            if (!decoded || !valid()) return 1;
            decoded.get()[0] ^= 1u;
            if (valid()) return 1;
            decoded.get()[0] ^= 1u;
            if (!valid()) return 1;
            std::fill(decoded.get() + static_cast<size_t>(art->rows) * static_cast<size_t>(width) * 4u,
                      decoded.get() + size, 0u);
            if (valid()) return 1;
        }
        if (overlay) {
            auto altered = art->indices;
            altered.back() ^= 1;
            if (psx_game_sky_overlay(art->width, art->rows, art->band, altered.data(), &bytes, &kind) ||
                bytes || kind != PSX_SKY_ATLAS_INDEXED) return 1;
            if (psx_game_sky_overlay(art->width, art->rows, art->band + 1, art->indices.data(), &bytes, &kind) ||
                bytes || kind != PSX_SKY_ATLAS_INDEXED) return 1;
        }
        if (hash != 0xC9D53ACFE66EB10Bull) {
            for (int32_t row = 0; row < art->rows - art->band; ++row) {
                const size_t first = static_cast<size_t>(row) * 1280u;
                if (art->indices[first] != art->indices[first + 1279u]) {
                    std::cerr << "A cloud panorama must join at the horizontal wrap.\n";
                    return 1;
                }
            }
        }
    }
    if (disruptor::sky_art::find(picture, -1)) return 1;
    picture.width = 640;
    if (disruptor::sky_art::find(picture, 128)) return 1;
    picture.width = 1280;
    picture.hash = 0;
    if (disruptor::sky_art::find(picture, 128)) return 1;
    return 0;
}
