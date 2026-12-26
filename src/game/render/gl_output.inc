/* The presenter owns the GL image until its swap succeeds. A DXGI error can still show that image through SDL. */
#include "gl_composition.h"

typedef struct {
    GlComposition *surface;
    void (APIENTRY *clip)(GLenum, GLenum);
    GLuint fbo, buffer;
    int width, height, active, inverted, copied, queued, failed, acquired, endpoint;
} GlWindowOutput;

static _Thread_local GlWindowOutput s_output;

static GlPlatformFunction output_resolve(const char *name) {
    return (GlPlatformFunction)SDL_GL_GetProcAddress(name);
}

static void output_close(void) {
    if (s_output.fbo) p_glDeleteFramebuffers(1, &s_output.fbo);
    const GlCompositionClose result = gl_composition_close(s_output.surface);
    if (result.buffer_released && s_output.buffer) p_glDeleteRenderbuffers(1, &s_output.buffer);
    if (!result.detached) fprintf(stderr, "psxrecomp: GL output handoff pending after close\n");
    s_output = (GlWindowOutput){0};
}

static void output_open(void) {
    const char *setting = getenv("PSX_GL_COMPOSITION");
    if (setting && *setting == '0') return;
    if (!s_layer_prog || !s_interp_thread_vao || !SDL_GL_ExtensionSupported("GL_ARB_clip_control") ||
        !p_glGenRenderbuffers || !p_glDeleteRenderbuffers ||
        !p_glFramebufferRenderbuffer || !p_glBlitFramebuffer || !wide_transfer_ready()) return;
    GLint samples = 0;
    glGetIntegerv(0x80A9 /* GL_SAMPLES */, &samples);
    if (!wide_transfer_succeeded() || samples > 1 || glIsEnabled(0x8DB9 /* GL_FRAMEBUFFER_SRGB */)) return;
    s_output.clip = (void *)SDL_GL_GetProcAddress("glClipControl");
    if (!s_output.clip) return;
    p_glGenRenderbuffers(1, &s_output.buffer);
    if (!wide_transfer_succeeded() || !s_output.buffer) goto fail;
    s_output.surface = gl_composition_open(output_resolve, s_output.buffer, &s_output.width, &s_output.height);
    if (!s_output.surface) goto fail;
    p_glGenFramebuffers(1, &s_output.fbo);
    if (!wide_transfer_succeeded() || !s_output.fbo || !gl_composition_lock(s_output.surface)) goto fail;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s_output.fbo);
    p_glFramebufferRenderbuffer(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, PSXGL_RENDERBUFFER, s_output.buffer);
    const int complete = p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    if (!gl_composition_unlock(s_output.surface) || !complete || !wide_transfer_succeeded()) goto fail;
    fprintf(stdout, "psxrecomp: GL presenter prepared shared output at %dx%d\n", s_output.width, s_output.height);
    return;
fail:
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    output_close();
    (void)wide_transfer_ready();
}

static GLuint output_target(int thread) {
    if (!thread || !s_output.active) return 0;
    if (!s_output.inverted) {
        s_output.clip(0x8CA2 /* GL_UPPER_LEFT */, 0x935E /* GL_NEGATIVE_ONE_TO_ONE */);
        s_output.inverted = 1;
    }
    return s_output.fbo;
}

static int output_row(int thread, int y, int height) {
    return thread && s_output.active ? s_output.height - y - height : y;
}

static void output_finish(float shown) {
    if (!s_output.active) return;
    if (s_output.inverted) {
        s_output.clip(0x8CA1 /* GL_LOWER_LEFT */, 0x935E /* GL_NEGATIVE_ONE_TO_ONE */);
        s_output.inverted = 0;
    }
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    s_output.acquired = !gl_composition_unlock(s_output.surface);
    if (s_output.acquired) s_output.failed = 1;
    s_output.endpoint = shown == 1.0f;
    if (shown >= 0.0f && !s_output.failed) {
        s_output.queued = gl_composition_prepare(s_output.surface);
        if (!s_output.queued) s_output.failed = 1;
    }
}

/* Reading a preview must not retire the independent copy already prepared for DXGI. */
static int output_redraw(void) {
    if (!wide_transfer_ready()) return 0;
    const int width = s_output.width, height = s_output.height;
    if (width < 1 || height < 1 || (size_t)width > SIZE_MAX / 4 / (size_t)height) return 0;
    const size_t bytes = (size_t)width * height * 4;
    void *pixels = malloc(bytes);
    if (!pixels) return 0;
    const GLenum parameters[] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS,
                                 GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS};
    enum { count = sizeof parameters / sizeof parameters[0], pack_buffer = 0x88EB };
    GLint saved[count], pack, unpack;
    for (int i = 0; i < count; ++i) glGetIntegerv(parameters[i], &saved[i]);
    glGetIntegerv(0x88ED /* GL_PIXEL_PACK_BUFFER_BINDING */, &pack);
    glGetIntegerv(0x88EF /* GL_PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
    if (!wide_transfer_succeeded()) {
        free(pixels);
        return 0;
    }
    p_glBindBuffer(pack_buffer, 0);
    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0);
    for (int i = 0; i < count; ++i)
        glPixelStorei(parameters[i], parameters[i] == GL_PACK_ALIGNMENT || parameters[i] == GL_UNPACK_ALIGNMENT ? 1 : 0);
    int available = wide_transfer_succeeded();
    if (available && s_output.acquired) {
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_output.fbo);
        if (wide_transfer_succeeded()) glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
        else available = 0;
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
        available = wide_transfer_succeeded() && available;
    } else if (available) {
        available = gl_composition_read(s_output.surface, pixels, bytes);
    }
    if (available) {
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glViewport(0, 0, width, height);
        p_glActiveTexture(PSXGL_TEXTURE0);
        const GLuint texture = make_tex(GL_RGBA8, width, height, GL_BGRA, GL_UNSIGNED_BYTE);
        if (texture) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
        available = wide_transfer_succeeded() && texture;
        if (available) {
            p_glUseProgram(s_layer_prog);
            p_glUniform1i(s_layer_uTex, 0);
            p_glUniform4f(s_layer_uUvRect, 0.f, 0.f, 1.f, 1.f);
            p_glBindVertexArray(s_interp_thread_vao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            p_glBindVertexArray(0);
            p_glUseProgram(0);
            available = wide_transfer_succeeded();
        }
        if (texture) glDeleteTextures(1, &texture);
    }
    for (int i = 0; i < count; ++i) glPixelStorei(parameters[i], saved[i]);
    p_glBindBuffer(pack_buffer, (GLuint)pack);
    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
    available = wide_transfer_succeeded() && available;
    free(pixels);
    s_output.copied = available;
    return available;
}

/* The chain never owns the GL image. It can still be read if presenting the copy failed. */
static int output_copy_back(int allow_redraw) {
    if (!s_output.active || s_output.copied) return 1;
    if (!s_output.acquired && !gl_composition_lock(s_output.surface)) return allow_redraw && output_redraw();
    s_output.acquired = 1;
    const int width = s_output.width, height = s_output.height;
    glDisable(GL_SCISSOR_TEST);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_output.fbo);
    p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER, 0);
    p_glBlitFramebuffer(0, 0, width, height, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    s_output.copied = wide_transfer_succeeded();
    if (!s_output.copied && allow_redraw) (void)output_redraw();
    s_output.acquired = !gl_composition_unlock(s_output.surface);
    if (s_output.acquired) {
        s_output.failed = 1;
        s_output.queued = 0;
    }
    return s_output.copied;
}

static int output_back(void) {
    return output_copy_back(1);
}

static int output_size_current(void) {
    int width = 0, height = 0;
    SDL_GL_GetDrawableSize(s_win, &width, &height);
    return width == s_output.width && height == s_output.height;
}
