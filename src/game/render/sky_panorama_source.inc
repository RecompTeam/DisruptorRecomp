#include "game_host.h"

#if __has_include(<webp/decode.h>)
#include <webp/decode.h>
#else
#include <src/webp/decode.h>
#endif

extern const unsigned char disruptor_sky_rooftops_clouds[];
extern const size_t disruptor_sky_rooftops_clouds_size;
extern const unsigned char disruptor_sky_chemical_factory[];
extern const size_t disruptor_sky_chemical_factory_size;
extern const unsigned char disruptor_sky_triton_night[];
extern const size_t disruptor_sky_triton_night_size;

typedef enum { NIGHT_TERRAIN, SKY_CHEMICAL, SKY_ROOFTOPS } NightSky;

static void night_free_pixels(SDL_Surface *rgb) {
#if defined(PSX_SDL3)
    SDL_DestroySurface(rgb);
#else
    SDL_FreeSurface(rgb);
#endif
}

static SDL_Surface *night_webp(const unsigned char *data, size_t size) {
    int width, height;
    if (!WebPGetInfo(data, size, &width, &height)) return NULL;
#if defined(PSX_SDL3)
    SDL_Surface *rgb = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGB24);
#else
    SDL_Surface *rgb = SDL_CreateRGBSurfaceWithFormat(0, width, height, 24, SDL_PIXELFORMAT_RGB24);
#endif
    if (!rgb) return NULL;
    if (WebPDecodeRGBInto(data, size, rgb->pixels, (size_t)rgb->pitch * height, rgb->pitch)) return rgb;
    night_free_pixels(rgb);
    return NULL;
}

#if defined(DISRUPTOR_DEV_TOOLS)
static SDL_Surface *night_preview_bmp(NightSky sky) {
    const char *base = SDL_GetBasePath();
    char *path = NULL;
    if (base) SDL_asprintf(&path, "%s%s", base, sky == SKY_CHEMICAL ? "chemical-factory-preview.bmp" : "upper-deck-night.bmp");
#if !defined(PSX_SDL3)
    SDL_free((void *)base);
#endif
    SDL_Surface *bmp = path ? SDL_LoadBMP(path) : NULL;
    SDL_free(path);
    if (!bmp) return NULL;
#if defined(PSX_SDL3)
    SDL_Surface *rgb = SDL_ConvertSurface(bmp, SDL_PIXELFORMAT_RGB24);
#else
    SDL_Surface *rgb = SDL_ConvertSurfaceFormat(bmp, SDL_PIXELFORMAT_RGB24, 0);
#endif
    night_free_pixels(bmp);
    return rgb;
}
#endif

static inline SDL_Surface *night_preview_pixels(NightSky sky) {
#if defined(DISRUPTOR_DEV_TOOLS)
    if (sky != SKY_ROOFTOPS) return night_preview_bmp(sky);
#else
    (void)sky;
#endif
    return NULL;
}

static inline SDL_Surface *night_embedded_pixels(NightSky sky) {
    if (sky == SKY_ROOFTOPS) return night_webp(disruptor_sky_rooftops_clouds, disruptor_sky_rooftops_clouds_size);
    if (sky == SKY_CHEMICAL) return night_webp(disruptor_sky_chemical_factory, disruptor_sky_chemical_factory_size);
    return night_webp(disruptor_sky_triton_night, disruptor_sky_triton_night_size);
}

static inline SDL_Surface *night_pixels(NightSky sky) {
    SDL_Surface *preview = night_preview_pixels(sky);
    return preview ? preview : night_embedded_pixels(sky);
}
