#ifndef PSX_GPU_VK_UI_H
#define PSX_GPU_VK_UI_H

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family, frames;
    VkFormat format;
    VkRenderPass pass;
    PFN_vkGetInstanceProcAddr load;
} PsxVkUiInfo;

/* The presenter owns all handles. The callback records into an active single-sampled overlay pass on the game thread.
 */
typedef int (*PsxVkUiPrepare)(int width, int height);
typedef void (*PsxVkUiDraw)(VkCommandBuffer commands, VkRenderPass pass, VkFormat format);
int vk_renderer_ui_info(PsxVkUiInfo *out);
void vk_renderer_ui_bind(int (*visible)(void), PsxVkUiPrepare prepare, PsxVkUiDraw draw);
void vk_renderer_ui_wait(void);

#ifdef __cplusplus
}
#endif
#endif
