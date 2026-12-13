#ifndef PSX_GPU_VIEW_PITCH_H
#define PSX_GPU_VIEW_PITCH_H

#include <math.h>

typedef struct {
    float center_x, horizon, focal_x, focal_y;
    float pitch_sin, pitch_cos, yaw_sin, yaw_cos;
    int active;
} PsxViewRotation;

typedef struct {
    float x, y, w;
} PsxViewPoint;

static inline PsxViewRotation psx_view_rotation(double yaw, double turn, double center_x, double horizon,
                                                double focal_x, double focal_y) {
    PsxViewRotation view = {0};
    view.center_x = (float)center_x;
    view.horizon = (float)horizon;
    view.focal_x = (float)focal_x;
    view.focal_y = (float)focal_y;
    view.pitch_cos = view.yaw_cos = 1.0f;
    if (!isfinite(center_x) || !isfinite(horizon) || !isfinite(focal_x) || !isfinite(focal_y) || focal_x <= 1.0 ||
        focal_y <= 1.0)
        return view;
    const double slope = (horizon - 120.0) / focal_y;
    if (slope != 0.0) {
        const double cosine = 1.0 / sqrt(1.0 + slope * slope);
        view.pitch_cos = (float)cosine;
        view.pitch_sin = (float)(slope * cosine);
    }
    if (isfinite(yaw) && isfinite(turn) && yaw != 0.0 && turn > 0.0) {
        const double radians = fmax(-4.0, fmin(4.0, yaw)) * (6.2831853071795864769 / turn);
        view.yaw_cos = (float)cos(radians);
        view.yaw_sin = (float)sin(radians);
    }
    view.active = view.pitch_sin != 0.0f || view.yaw_sin != 0.0f;
    return view;
}

/* Source positions include the guest horizon shift. Rotate the original ray about the eye, retaining signed clip w. */
static inline PsxViewPoint psx_view_rotate(const PsxViewRotation *view, float x, float y, float base_x, float base_y) {
    const float cx = base_x + view->center_x;
    const float u = (x - cx) / view->focal_x;
    const float v = (y - (base_y + view->horizon)) / view->focal_y;
    const float forward = view->yaw_cos - u * view->yaw_sin;
    const float w = forward * view->pitch_cos - v * view->pitch_sin;
    const PsxViewPoint result = {
        cx * w + view->focal_x * (u * view->yaw_cos + view->yaw_sin),
        (base_y + 120.0f) * w + view->focal_y * (v * view->pitch_cos + forward * view->pitch_sin), w};
    return result;
}

typedef struct {
    int left, top, right, bottom;
} PsxViewBounds;

/* Inverse-rotate all four viewport rays. A source rectangle outside this union cannot reach the shown frame. */
static inline PsxViewBounds psx_view_source_bounds(const PsxViewRotation *view, float base_x, float base_y,
                                                   PsxViewBounds visible) {
    PsxViewBounds source = visible;
    const float cx = base_x + view->center_x;
    for (int i = 0; i < 4; ++i) {
        const float u = ((float)(i & 1 ? visible.right : visible.left) - cx) / view->focal_x;
        const float v = ((float)(i & 2 ? visible.bottom : visible.top) - (base_y + 120.0f)) / view->focal_y;
        const float forward = view->pitch_cos + v * view->pitch_sin;
        const float z = forward * view->yaw_cos + u * view->yaw_sin;
        if (z <= 0.0001f) {
            const PsxViewBounds unbounded = {-65536, -65536, 65536, 65536};
            return unbounded;
        }
        const float x = cx + view->focal_x * (u * view->yaw_cos - forward * view->yaw_sin) / z;
        const float y = base_y + view->horizon + view->focal_y * (v * view->pitch_cos - view->pitch_sin) / z;
        source.left = (int)fminf((float)source.left, floorf(x) - 1.0f);
        source.right = (int)fmaxf((float)source.right, ceilf(x) + 1.0f);
        source.top = (int)fminf((float)source.top, floorf(y) - 1.0f);
        source.bottom = (int)fmaxf((float)source.bottom, ceilf(y) + 1.0f);
    }
    return source;
}

#endif
