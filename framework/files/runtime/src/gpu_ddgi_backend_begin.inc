#ifdef PSX_HAVE_VULKAN
#include "gpu_vk_light_graph.h"
#include "gpu_vk_renderer.h"
static int s_ddgi_vk_active, s_ddgi_vk_between;
static float s_ddgi_vk_pitch_sin, s_ddgi_vk_pitch_cos=1.0f;
static unsigned vk_ddgi_program(const char *vertex,const char *fragment);
static void vk_ddgi_draw_buffer(unsigned t){vk_light_buffers(t ? 1 : 0,&t);}
static void ddgi_gl_enable(unsigned c){glEnable(c);}
static void ddgi_gl_disable(unsigned c){glDisable(c);}
static int ddgi_gl_enabled(unsigned c){return glIsEnabled(c);}
static int ddgi_vk_clear_known; static float s_ddgi_vk_clear[3];
#pragma push_macro("build_program")
#undef build_program
#define build_program(v,f) (s_ddgi_vk_active ? (vk_ddgi_program(v,f)) : build_program(v,f))
#pragma push_macro("make_tex")
#undef make_tex
#define make_tex(i,w,h,f,t) (s_ddgi_vk_active ? (vk_light_image(i,w,h)) : make_tex(i,w,h,f,t))
#pragma push_macro("make_fbo")
#undef make_fbo
#define make_fbo(p,c,d) (s_ddgi_vk_active ? (vk_light_target(p,c,d)) : make_fbo(p,c,d))
#pragma push_macro("depth_stencil_texture")
#undef depth_stencil_texture
#define depth_stencil_texture(w,h) (s_ddgi_vk_active ? (vk_light_image(0x88f0u,w,h)) : depth_stencil_texture(w,h))
#pragma push_macro("wide_get_error")
#define wide_get_error() (s_ddgi_vk_active ? (vk_light_ok() ? GL_NO_ERROR : GL_INVALID_OPERATION) : wide_get_error())
#pragma push_macro("wide_transfer_succeeded")
#undef wide_transfer_succeeded
#define wide_transfer_succeeded() (s_ddgi_vk_active ? (vk_light_ok()) : wide_transfer_succeeded())
#pragma push_macro("p_glGetUniformLocation")
#undef p_glGetUniformLocation
#define p_glGetUniformLocation(p,n) (s_ddgi_vk_active ? (vk_light_location(p,n)) : p_glGetUniformLocation(p,n))
#pragma push_macro("p_glUseProgram")
#undef p_glUseProgram
#define p_glUseProgram(p) (s_ddgi_vk_active ? (vk_light_use(p)) : p_glUseProgram(p))
#pragma push_macro("p_glUniform1i")
#undef p_glUniform1i
#define p_glUniform1i(p,v) (s_ddgi_vk_active ? (vk_light_int(p,v)) : p_glUniform1i(p,v))
#pragma push_macro("p_glUniform1f")
#undef p_glUniform1f
#define p_glUniform1f(p,v) (s_ddgi_vk_active ? (vk_light_float(p,v)) : p_glUniform1f(p,v))
#pragma push_macro("p_glUniform4f")
#undef p_glUniform4f
#define p_glUniform4f(p,x,y,z,w) (s_ddgi_vk_active ? (vk_light_vec4(p,x,y,z,w)) : p_glUniform4f(p,x,y,z,w))
#pragma push_macro("p_glUniform4fv")
#undef p_glUniform4fv
#define p_glUniform4fv(p,n,v) (s_ddgi_vk_active ? (vk_light_vec(p,n,v)) : p_glUniform4fv(p,n,v))
#pragma push_macro("p_glActiveTexture")
#undef p_glActiveTexture
#define p_glActiveTexture(u) (s_ddgi_vk_active ? (vk_light_unit(u)) : p_glActiveTexture(u))
#pragma push_macro("glBindTexture")
#undef glBindTexture
#define glBindTexture(t,i) (s_ddgi_vk_active ? (vk_light_bind(t,i)) : glBindTexture(t,i))
#pragma push_macro("glTexParameteri")
#undef glTexParameteri
#define glTexParameteri(t,p,v) (s_ddgi_vk_active ? (vk_light_filter(p,v)) : glTexParameteri(t,p,v))
#pragma push_macro("glTexImage2D")
#undef glTexImage2D
#define glTexImage2D(t,l,i,w,h,b,f,k,d) (s_ddgi_vk_active ? (vk_light_storage(i,w,h)) : glTexImage2D(t,l,i,w,h,b,f,k,d))
#pragma push_macro("glTexSubImage2D")
#undef glTexSubImage2D
#define glTexSubImage2D(t,l,x,y,w,h,f,k,d) (s_ddgi_vk_active ? (vk_light_upload(x,y,w,h,f,k,d)) : glTexSubImage2D(t,l,x,y,w,h,f,k,d))
#pragma push_macro("glGenTextures")
#undef glGenTextures
#define glGenTextures(n,p) (s_ddgi_vk_active ? (vk_light_names(0,n,p)) : glGenTextures(n,p))
#pragma push_macro("glDeleteTextures")
#undef glDeleteTextures
#define glDeleteTextures(n,p) (s_ddgi_vk_active ? (vk_light_delete(0,n,p)) : glDeleteTextures(n,p))
#pragma push_macro("p_glGenFramebuffers")
#undef p_glGenFramebuffers
#define p_glGenFramebuffers(n,p) (s_ddgi_vk_active ? (vk_light_names(1,n,p)) : p_glGenFramebuffers(n,p))
#pragma push_macro("p_glDeleteFramebuffers")
#undef p_glDeleteFramebuffers
#define p_glDeleteFramebuffers(n,p) (s_ddgi_vk_active ? (vk_light_delete(1,n,p)) : p_glDeleteFramebuffers(n,p))
#pragma push_macro("p_glBindFramebuffer")
#undef p_glBindFramebuffer
#define p_glBindFramebuffer(t,i) (s_ddgi_vk_active ? (vk_light_fbo(t,i)) : p_glBindFramebuffer(t,i))
#pragma push_macro("p_glFramebufferTexture2D")
#undef p_glFramebufferTexture2D
#define p_glFramebufferTexture2D(t,a,tex,id,l) (s_ddgi_vk_active ? (vk_light_attach(a,id)) : p_glFramebufferTexture2D(t,a,tex,id,l))
#pragma push_macro("p_glCheckFramebufferStatus")
#undef p_glCheckFramebufferStatus
#define p_glCheckFramebufferStatus(t) (s_ddgi_vk_active ? ((vk_light_complete() ? PSXGL_FRAMEBUFFER_COMPLETE : 0u)) : p_glCheckFramebufferStatus(t))
#pragma push_macro("p_glDrawBuffers")
#undef p_glDrawBuffers
#define p_glDrawBuffers(n,p) (s_ddgi_vk_active ? (vk_light_buffers(n,p)) : p_glDrawBuffers(n,p))
#pragma push_macro("glDrawBuffer")
#undef glDrawBuffer
#define glDrawBuffer(t) (s_ddgi_vk_active ? (vk_ddgi_draw_buffer(t)) : glDrawBuffer(t))
#pragma push_macro("glReadBuffer")
#undef glReadBuffer
#define glReadBuffer(t) (s_ddgi_vk_active ? ((void)0) : glReadBuffer(t))
#pragma push_macro("glViewport")
#undef glViewport
#define glViewport(x,y,w,h) (s_ddgi_vk_active ? (vk_light_rect(0,x,y,w,h)) : glViewport(x,y,w,h))
#pragma push_macro("glScissor")
#undef glScissor
#define glScissor(x,y,w,h) (s_ddgi_vk_active ? (vk_light_rect(1,x,y,w,h)) : glScissor(x,y,w,h))
#pragma push_macro("glEnable")
#undef glEnable
#define glEnable(cap) (s_ddgi_vk_active ? (vk_light_enable(cap,1)) : ddgi_gl_enable(cap))
#pragma push_macro("glDisable")
#undef glDisable
#define glDisable(cap) (s_ddgi_vk_active ? (vk_light_enable(cap,0)) : ddgi_gl_disable(cap))
#pragma push_macro("glIsEnabled")
#undef glIsEnabled
#define glIsEnabled(cap) (s_ddgi_vk_active ? (vk_light_enabled(cap)) : ddgi_gl_enabled(cap))
#pragma push_macro("glColorMask")
#undef glColorMask
#define glColorMask(r,g,b,a) (s_ddgi_vk_active ? (vk_light_color_mask(r,g,b,a)) : glColorMask(r,g,b,a))
#pragma push_macro("glDepthMask")
#undef glDepthMask
#define glDepthMask(v) (s_ddgi_vk_active ? (vk_light_depth_mask(v)) : glDepthMask(v))
#pragma push_macro("glDepthFunc")
#undef glDepthFunc
#define glDepthFunc(v) (s_ddgi_vk_active ? (vk_light_depth_func(v)) : glDepthFunc(v))
#pragma push_macro("glClearColor")
#undef glClearColor
#define glClearColor(r,g,b,a) (s_ddgi_vk_active ? (vk_light_color(r,g,b,a)) : glClearColor(r,g,b,a))
#pragma push_macro("glClearDepth")
#undef glClearDepth
#define glClearDepth(v) (s_ddgi_vk_active ? (vk_light_clear_depth(v)) : glClearDepth(v))
#pragma push_macro("glClear")
#undef glClear
#define glClear(m) (s_ddgi_vk_active ? (vk_light_clear(m)) : glClear(m))
#pragma push_macro("glGetIntegerv")
#undef glGetIntegerv
#define glGetIntegerv(p,v) (s_ddgi_vk_active ? (vk_light_get(p,v)) : glGetIntegerv(p,v))
#pragma push_macro("glGetFloatv")
#undef glGetFloatv
#define glGetFloatv(p,v) (s_ddgi_vk_active ? (vk_light_get_float(p,v)) : glGetFloatv(p,v))
#pragma push_macro("glGetBooleanv")
#undef glGetBooleanv
#define glGetBooleanv(p,v) (s_ddgi_vk_active ? (vk_light_get_mask(v)) : glGetBooleanv(p,v))
#pragma push_macro("p_glBlendFuncSeparate")
#undef p_glBlendFuncSeparate
#define p_glBlendFuncSeparate(a,b,c,d) (s_ddgi_vk_active ? (vk_light_blend_func(a,b,c,d)) : p_glBlendFuncSeparate(a,b,c,d))
#pragma push_macro("p_glBlendEquationSeparate")
#undef p_glBlendEquationSeparate
#define p_glBlendEquationSeparate(a,b) (s_ddgi_vk_active ? ((void)0) : p_glBlendEquationSeparate(a,b))
#pragma push_macro("p_glBlendColor")
#undef p_glBlendColor
#define p_glBlendColor(a,b,c,d) (s_ddgi_vk_active ? ((void)0) : p_glBlendColor(a,b,c,d))
#pragma push_macro("p_glBindVertexArray")
#undef p_glBindVertexArray
#define p_glBindVertexArray(v) (s_ddgi_vk_active ? ((void)0) : p_glBindVertexArray(v))
#pragma push_macro("glDrawArrays")
#undef glDrawArrays
#define glDrawArrays(m,f,n) (s_ddgi_vk_active ? (vk_light_draw(f,n)) : glDrawArrays(m,f,n))
#pragma push_macro("p_glFenceSync")
#undef p_glFenceSync
#define p_glFenceSync(a,b) (s_ddgi_vk_active ? ((GLsync)0) : p_glFenceSync(a,b))
#pragma push_macro("p_glDeleteSync")
#undef p_glDeleteSync
#define p_glDeleteSync(v) (s_ddgi_vk_active ? ((void)0) : p_glDeleteSync(v))
#pragma push_macro("glFlush")
#undef glFlush
#define glFlush() (s_ddgi_vk_active ? ((void)0) : glFlush())
#pragma push_macro("glPixelStorei")
#undef glPixelStorei
#define glPixelStorei(p,v) (s_ddgi_vk_active ? ((void)0) : glPixelStorei(p,v))
#pragma push_macro("s_raster_ok")
#undef s_raster_ok
#define s_raster_ok (s_ddgi_vk_active || s_raster_ok)
#pragma push_macro("s_raw_tex")
#undef s_raw_tex
#define s_raw_tex (s_ddgi_vk_active ? VK_LIGHT_RAW : s_raw_tex)
#pragma push_macro("s_clear_known")
#undef s_clear_known
#define s_clear_known (s_ddgi_vk_active ? ddgi_vk_clear_known : s_clear_known)
#pragma push_macro("s_clear_rgb")
#undef s_clear_rgb
#define s_clear_rgb (s_ddgi_vk_active ? s_ddgi_vk_clear : s_clear_rgb)
#pragma push_macro("s_interp_enabled")
#undef s_interp_enabled
#define s_interp_enabled (s_ddgi_vk_active ? s_ddgi_vk_between : s_interp_enabled)
#else
#define s_ddgi_vk_active 0
#endif
