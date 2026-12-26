#ifndef PSX_GPU_VK_LIGHT_GRAPH_H
#define PSX_GPU_VK_LIGHT_GRAPH_H
#include <stdint.h>
#include "gpu_scene_frame.h"
enum {
    VK_LIGHT_RAW = 1,
    VK_LIGHT_COLOR,
    VK_LIGHT_DEPTH,
    VK_LIGHT_SHADE,
    VK_LIGHT_COLOR_MS,
    VK_LIGHT_SCRATCH_FIRST = 8
};
enum {
    VK_LIGHT_TRACE = 1,
    VK_LIGHT_UPDATE,
    VK_LIGHT_CLASSIFY,
    VK_LIGHT_SUNMAP,
    VK_LIGHT_AIR,
    VK_LIGHT_MIX,
    VK_LIGHT_LAMP,
    VK_LIGHT_MIX_SINGLE,
    VK_LIGHT_COPY,
    VK_LIGHT_FLAT
};
unsigned vk_light_program(unsigned id);
int vk_light_location(unsigned program, const char *name);
void vk_light_use(unsigned program);
void vk_light_int(int location, int value);
void vk_light_float(int location, float value);
void vk_light_vec(int location, int count, const float *values);
void vk_light_vec4(int location, float x, float y, float z, float w);
unsigned vk_light_image(unsigned format, int w, int h);
int vk_light_target(unsigned *id, unsigned color, unsigned depth);
void vk_light_names(int fbo, int n, unsigned *ids);
void vk_light_delete(int fbo, int n, const unsigned *ids);
void vk_light_unit(unsigned unit);
void vk_light_bind(unsigned target, unsigned id);
void vk_light_filter(unsigned pname, int value);
void vk_light_storage(unsigned format, int w, int h);
void vk_light_upload(int x, int y, int w, int h, unsigned format, unsigned type, const void *pixels);
void vk_light_fbo(unsigned target, unsigned id);
void vk_light_attach(unsigned attachment, unsigned id);
void vk_light_buffers(int n, const unsigned *attachments);
int vk_light_complete(void);
void vk_light_rect(int scissor, int x, int y, int w, int h);
void vk_light_enable(unsigned cap, int on);
int vk_light_enabled(unsigned cap);
void vk_light_color(float r, float g, float b, float a);
void vk_light_color_mask(int r, int g, int b, int a);
void vk_light_depth_mask(int on);
void vk_light_depth_func(unsigned func);
void vk_light_clear_depth(double value);
void vk_light_clear(unsigned mask);
void vk_light_blend_func(unsigned src, unsigned dst, unsigned src_a, unsigned dst_a);
void vk_light_get(unsigned key, int *v);
void vk_light_get_float(unsigned key, float *v);
void vk_light_get_mask(unsigned char *v);
void vk_light_draw(int first, int count);
int vk_light_ok(void);
int psx_ddgi_vk_probe_view(void);
int psx_ddgi_render_vk(int source_y, int height, int width, int scale, int target_w, int target_h, int x, int y,
                       int ao_mode, const GpuSceneLighting *light, const float uv[4], const float ao_grid[2],
                       int between, float alpha,
                       int multisamples, const float clear[3]);
void psx_ddgi_end_vk(void);
void vk_renderer_set_light_enabled(int enabled);
#endif
