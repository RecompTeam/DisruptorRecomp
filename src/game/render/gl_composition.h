#ifndef DISRUPTOR_GL_COMPOSITION_H
#define DISRUPTOR_GL_COMPOSITION_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*GlPlatformFunction)(void);
typedef GlPlatformFunction (*GlPlatformResolve)(const char *);
typedef struct GlComposition GlComposition;
typedef uint64_t (*GlOutputClock)(void);
typedef int (*GlOutputSubmit)(GlComposition *, int timed);
enum { GL_OUTPUT_BUSY = -3, GL_OUTPUT_RESIZED = -2, GL_OUTPUT_WAIT_FOR_ENDPOINT = 2 };

/* Negative results skip this slot. Only a driver failure should disable the shared output. */
static inline int gl_output_submit(GlComposition *surface, GlOutputClock now, uint64_t expires,
                                   uint64_t *submitted, GlOutputSubmit present) {
    const uint64_t start = now();
    if (expires && start >= expires) return -1;
    *submitted = start;
    return present(surface, expires != 0);
}

/* Owned by the presenter, using its current WGL context. Only an unrestricted endpoint can attach the visual. */
GlComposition *gl_composition_open(GlPlatformResolve resolve, unsigned renderbuffer, int *width, int *height);
int gl_composition_lock(GlComposition *surface);
int gl_composition_unlock(GlComposition *surface);
int gl_composition_prepare(GlComposition *surface);
int gl_composition_present(GlComposition *surface, int endpoint, GlOutputClock now, uint64_t expires, uint64_t *submitted);
int gl_composition_read(GlComposition *surface, void *pixels, size_t capacity);
/* WGL may release the GL buffer while a desktop handoff still needs a retry. */
typedef struct {
    int buffer_released;
    int detached;
} GlCompositionClose;
GlCompositionClose gl_composition_close(GlComposition *surface);

/* A successful ordinary swap on either context replaces the visual. */
int gl_composition_visible(void);
int gl_composition_hide(void);

#ifdef __cplusplus
}
#endif
#endif
