#ifndef DISRUPTOR_VULKAN_TEST_BACKEND_H
#define DISRUPTOR_VULKAN_TEST_BACKEND_H

int vk_renderer_test_context_unavailable(void);
int vk_renderer_test_supports_samples(int count);
int vk_renderer_test_samples(int base_x);
int vk_renderer_test_fail_staging(int allocation);
int vk_renderer_test_prior_layer(void);
int vk_renderer_test_replay_sprite_mask(void);
int vk_renderer_test_present_strip(void);
int vk_renderer_test_camera_bands(void);

#endif
