#ifndef PSX_GPU_VK_SURFACE_H
#define PSX_GPU_VK_SURFACE_H

#include <vulkan/vulkan.h>

/* Interpolate the edges first. Only the sampler knows the physical size of a supersampled texel. */
static inline void vk_surface_uv(float uv[4], int x, int y, int width, int height, int image_width, int image_height) {
    uv[0] = (float)x / image_width;
    uv[1] = (float)y / image_height;
    uv[2] = (float)(x + width) / image_width;
    uv[3] = (float)(y + height) / image_height;
}

static inline int vk_surface_color_rank(VkFormat format) {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_UNORM: return 0;
        case VK_FORMAT_R8G8B8A8_UNORM: return 1;
        case VK_FORMAT_B8G8R8A8_SRGB: return 2;
        case VK_FORMAT_R8G8B8A8_SRGB: return 3;
        default: return 8;
    }
}

static inline VkSurfaceFormatKHR vk_surface_choose(const VkSurfaceFormatKHR *formats, uint32_t count) {
    VkSurfaceFormatKHR chosen = formats[0];
    if (count == 1 && chosen.format == VK_FORMAT_UNDEFINED) {
        chosen.format = VK_FORMAT_B8G8R8A8_UNORM;
        return chosen;
    }
    int best = 16;
    for (uint32_t i = 0; i < count; ++i) {
        int rank = vk_surface_color_rank(formats[i].format);
        if (formats[i].colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) rank += 4;
        if (rank < best) {
            best = rank;
            chosen = formats[i];
        }
    }
    return chosen;
}

#endif
