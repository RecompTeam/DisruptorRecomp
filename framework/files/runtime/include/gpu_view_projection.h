#ifndef PSX_CAMERA_PROJECTION_H
#define PSX_CAMERA_PROJECTION_H

#include <math.h>
#include <stdint.h>

/* Camera coordinates have positive Y down, as the GTE does. The output plane is centred on the gaze. */
typedef struct PsxCameraProjection {
    double sine, cosine;
    double focal_x, focal_y;
    double compression;
} PsxCameraProjection;

typedef struct PsxCameraRay {
    double x, y, z;
} PsxCameraRay;

typedef struct PsxCameraPoint {
    double x, y, depth;
} PsxCameraPoint;

typedef struct PsxCameraRect {
    double left, top, right, bottom;
} PsxCameraRect;

typedef struct PsxCameraBounds {
    double horizontal_scale, vertical_min, vertical_max;
} PsxCameraBounds;

enum { PSX_CAMERA_LEGACY, PSX_CAMERA_PERSPECTIVE, PSX_CAMERA_PANINI };

typedef struct PsxCameraFramePose {
    double yaw, centre_y, focal_scale;
    int mode;
} PsxCameraFramePose;

enum { PSX_CAMERA_FRAME_ROWS = 240, PSX_CAMERA_FRAME_SLOTS = 8 };
static inline int psx_camera_is_frame_band(int top, int height) {
    return height == PSX_CAMERA_FRAME_ROWS && top >= 0 && top <= 512 - height;
}
static inline int psx_camera_rows_overlap(int top, int height, int other_top, int other_height) {
    return top < other_top + other_height && other_top < top + height;
}

static inline int psx_camera_clear_retires_band(int top, int height, int band_top, int band_height) {
    return height == PSX_CAMERA_FRAME_ROWS ? psx_camera_rows_overlap(top, height, band_top, band_height)
        : top <= band_top && top + height >= band_top + band_height;
}

typedef struct PsxCameraFrameBand {
    int valid, base, top;
    PsxCameraFramePose pose;
} PsxCameraFrameBand;

typedef struct PsxCameraFrameLatch {
    PsxCameraFramePose draw, next;
    PsxCameraFrameBand bands[PSX_CAMERA_FRAME_SLOTS];
    int target_base, target_row, width, offset, source_width, backend;
    double horizontal_ratio;
    unsigned replacement;
} PsxCameraFrameLatch;

static inline void psx_camera_frame_invalidate(PsxCameraFrameLatch *latch) {
    for (int i = 0; i < PSX_CAMERA_FRAME_SLOTS; ++i) latch->bands[i].valid = 0;
    latch->replacement = 0;
}

static inline void psx_camera_frame_reset(PsxCameraFrameLatch *latch) {
    const PsxCameraFramePose neutral = {0.0, 120.0, 1.0, PSX_CAMERA_LEGACY};
    latch->draw = latch->next = neutral;
    latch->target_base = -1;
    latch->target_row = latch->width = latch->offset = latch->source_width = latch->backend = 0;
    latch->horizontal_ratio = 1.0;
    psx_camera_frame_invalidate(latch);
}

static inline int psx_camera_pose_equal(PsxCameraFramePose first, PsxCameraFramePose second) {
    return first.yaw == second.yaw && first.centre_y == second.centre_y &&
        first.focal_scale == second.focal_scale && first.mode == second.mode;
}

static inline const PsxCameraFrameBand *psx_camera_frame_find(const PsxCameraFrameLatch *latch, int base, int row) {
    if (base < 0) return 0;
    for (int i = 0; i < PSX_CAMERA_FRAME_SLOTS; ++i) {
        const PsxCameraFrameBand *band = &latch->bands[i];
        if (band->valid && band->base == base && row >= band->top && row < band->top + PSX_CAMERA_FRAME_ROWS)
            return band;
    }
    return 0;
}

static inline void psx_camera_frame_forget(PsxCameraFrameLatch *latch, int base, int top, int height) {
    for (int i = 0; i < PSX_CAMERA_FRAME_SLOTS; ++i) {
        PsxCameraFrameBand *band = &latch->bands[i];
        if (band->valid && band->base == base &&
            psx_camera_clear_retires_band(top, height, band->top, PSX_CAMERA_FRAME_ROWS)) band->valid = 0;
    }
}

static inline void psx_camera_frame_store(PsxCameraFrameLatch *latch, int base, int top, PsxCameraFramePose pose) {
    int chosen = -1;
    for (int i = 0; i < PSX_CAMERA_FRAME_SLOTS; ++i) {
        PsxCameraFrameBand *band = &latch->bands[i];
        if (band->valid && band->base == base &&
            psx_camera_rows_overlap(top, PSX_CAMERA_FRAME_ROWS, band->top, PSX_CAMERA_FRAME_ROWS)) {
            band->valid = 0;
            if (band->top == top) chosen = i;
        }
        if (!band->valid && chosen < 0) chosen = i;
    }
    if (chosen < 0) chosen = (int)(latch->replacement++ % PSX_CAMERA_FRAME_SLOTS);
    const PsxCameraFrameBand band = {1, base, top, pose};
    latch->bands[chosen] = band;
}

static inline int psx_camera_frame_select(PsxCameraFrameLatch *latch, int base, int row) {
    latch->target_base = base;
    latch->target_row = row;
    const PsxCameraFrameBand *band = psx_camera_frame_find(latch, base, row);
    const PsxCameraFramePose pose = band ? band->pose : latch->next;
    if (psx_camera_pose_equal(latch->draw, pose)) return 0;
    latch->draw = pose;
    return 1;
}

/* Several DMA lists can draw the same frame after the CPU has begun the next camera pose. */
static inline int psx_camera_frame_request(PsxCameraFrameLatch *latch, PsxCameraFramePose pose) {
    latch->next = pose;
    const PsxCameraFrameBand *band = psx_camera_frame_find(latch, latch->target_base, latch->target_row);
    if (band) return psx_camera_frame_select(latch, latch->target_base, latch->target_row);
    latch->draw = pose;
    return 1;
}

static inline void psx_camera_frame_copy(PsxCameraFrameLatch *latch, int source_base, int source_top,
                                         int target_base, int target_top, int copied) {
    const PsxCameraFrameBand *source = psx_camera_frame_find(latch, source_base, source_top);
    if (copied && source && source->top == source_top) {
        const PsxCameraFramePose pose = source->pose;
        psx_camera_frame_store(latch, target_base, target_top, pose);
    } else {
        psx_camera_frame_forget(latch, target_base, target_top, PSX_CAMERA_FRAME_ROWS);
    }
}

static inline int psx_camera_frame_resize(PsxCameraFrameLatch *latch, int width, int offset,
                                         int source_width, double horizontal_ratio, int backend) {
    if (latch->width == width && latch->offset == offset && latch->source_width == source_width &&
        latch->horizontal_ratio == horizontal_ratio && latch->backend == backend) return 0;
    latch->width = width;
    latch->offset = offset;
    latch->source_width = source_width;
    latch->horizontal_ratio = horizontal_ratio;
    latch->backend = backend;
    latch->target_base = -1;
    latch->target_row = 0;
    psx_camera_frame_invalidate(latch);
    latch->draw = latch->next;
    return 1;
}

/* The presented surface has the same row-overlap rule as the packet-side cache. */
typedef struct PsxCameraPresentBand {
    int valid, top, height, mode;
    float horizon, fx, fy;
    int projection_top;
    uint64_t material_clock;  /* zero without Dream lava, otherwise the band's tick plus one */
    int teleport_warp;
} PsxCameraPresentBand;

static inline void psx_camera_present_forget(PsxCameraPresentBand bands[2], int top, int height) {
    for (int i = 0; i < 2; ++i)
        if (bands[i].valid && psx_camera_clear_retires_band(top, height, bands[i].top, bands[i].height)) bands[i].valid = 0;
}

static inline void psx_camera_present_store(PsxCameraPresentBand bands[2], PsxCameraPresentBand pose) {
    psx_camera_present_forget(bands, pose.top, pose.height);
    if (pose.valid) bands[pose.top >= PSX_CAMERA_FRAME_ROWS] = pose;
}

static inline const PsxCameraPresentBand *psx_camera_present_find(const PsxCameraPresentBand bands[2], int row) {
    for (int i = 0; i < 2; ++i)
        if (bands[i].valid && row >= bands[i].top && row < bands[i].top + bands[i].height) return &bands[i];
    return 0;
}

static inline int psx_camera_present_note_projection(PsxCameraPresentBand bands[2], int top, int height, int projection_top) {
    int changed = 0;
    for (int i = 0; i < 2; ++i)
        if (bands[i].valid && psx_camera_rows_overlap(top, height, bands[i].top, bands[i].height) &&
            bands[i].projection_top != -1 && bands[i].projection_top != projection_top) {
            bands[i].projection_top = -1;
            changed = 1;
        }
    return changed;
}

static inline int psx_camera_present_contains(PsxCameraPresentBand pose, int top, int height) {
    return pose.valid && height > 0 && top >= pose.top && top + height <= pose.top + pose.height;
}

/* Depth reconstruction assumes the projection centre of the complete 240-row picture. */
static inline int psx_camera_present_covers(PsxCameraPresentBand pose, int top, int height) {
    return pose.valid && top == pose.top && height == pose.height && height == PSX_CAMERA_FRAME_ROWS &&
        pose.projection_top == pose.top;
}

/* A continuous row of projective strips bounds Panini's curvature error without bending shared polygon edges differently. */
#define PSX_CAMERA_STRIPS_PER_UNIT 8
/* The inner seven strips on either side stay rectilinear. The outer arcs start tangent to that plane. */
#define PSX_CAMERA_PLANAR_EDGE 0.875
#define PSX_CAMERA_LITERAL(value) #value
#define PSX_CAMERA_GLSL_NUMBER(value) PSX_CAMERA_LITERAL(value)

static inline double psx_camera_radius(double horizontal) {
    const double cell = floor(fabs(horizontal) * PSX_CAMERA_STRIPS_PER_UNIT);
    const double low = cell / PSX_CAMERA_STRIPS_PER_UNIT, high = (cell + 1.0) / PSX_CAMERA_STRIPS_PER_UNIT;
    const double t = fabs(horizontal) * PSX_CAMERA_STRIPS_PER_UNIT - cell;
    return hypot(1.0, low) * (1.0 - t) + hypot(1.0, high) * t;
}

static inline double psx_camera_inverse_depth(double horizontal, double d) {
    const double value = fabs(horizontal), factor = 1.0 + d;
    if (value <= PSX_CAMERA_PLANAR_EDGE || d == 0.0) return 1.0;
    /* Solve z + d*hypot(z, value - edge*z) = 1 + d, then invert the actual straight strip. */
    const double shifted = value - factor * PSX_CAMERA_PLANAR_EDGE;
    const double numerator = factor*factor - d*d*value*value;
    const double exact = numerator / (factor - d*d*value*PSX_CAMERA_PLANAR_EDGE + d*sqrt(numerator + shifted*shifted));
    double cell = floor((value / fmax(exact, 0.00001) - PSX_CAMERA_PLANAR_EDGE) * PSX_CAMERA_STRIPS_PER_UNIT);
    double result = exact;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const double low = cell / PSX_CAMERA_STRIPS_PER_UNIT, high = (cell + 1.0) / PSX_CAMERA_STRIPS_PER_UNIT;
        const double lower = (1.0 + d * hypot(1.0, low)) / factor;
        const double upper = (1.0 + d * hypot(1.0, high)) / factor;
        const double slope = (upper - lower) * PSX_CAMERA_STRIPS_PER_UNIT;
        result = (1.0 - value*slope) / (lower - slope*(low + PSX_CAMERA_PLANAR_EDGE));
        const double u=value/result - PSX_CAMERA_PLANAR_EDGE;
        if (u >= low - 1e-12 && u <= high + 1e-12) break;
        cell += u < low ? -1.0 : 1.0;
    }
    return result;
}

static inline double psx_camera_compression(int mode, double half_width, double focal_x) {
    if(mode!=PSX_CAMERA_PANINI || focal_x<=0.0 || !isfinite(half_width) || !isfinite(focal_x))return 0.0;
    const double tangent=half_width/focal_x;
    return tangent<=4.0?fmin(0.5,fmax(0.0,(tangent-1.0)*0.75)):0.0;
}

static inline PsxCameraProjection psx_camera_projection(double pitch, double focal_x, double focal_y,
                                                                      double half_width, double compression) {
    PsxCameraProjection result;
    result.sine = sin(pitch);
    result.cosine = cos(pitch);
    result.compression = fmin(fmax(compression, 0.0), 1.0);
    const double fit = result.compression==0.0 ? 1.0 :
        (1.0 + result.compression * psx_camera_radius(fmax(0.0, half_width / focal_x - PSX_CAMERA_PLANAR_EDGE))) / (1.0 + result.compression);
    result.focal_x = focal_x * fit;
    result.focal_y = focal_y * fit;
    return result;
}

static inline PsxCameraRay psx_camera_turn(PsxCameraProjection view, PsxCameraRay point) {
    PsxCameraRay turned = {point.x, view.cosine * point.y + view.sine * point.z,
                                   view.cosine * point.z - view.sine * point.y};
    return turned;
}

static inline PsxCameraRay psx_camera_untwist(PsxCameraProjection view, PsxCameraRay point) {
    PsxCameraRay untwisted = {point.x, view.cosine * point.y - view.sine * point.z,
                                      view.cosine * point.z + view.sine * point.y};
    return untwisted;
}

/* The Panini depth is homogeneous of degree one; along a ray its ordering is the perspective depth ordering. */
static inline PsxCameraPoint psx_camera_project(PsxCameraProjection view, PsxCameraRay point) {
    const PsxCameraRay turned = psx_camera_turn(view, point);
    const double radial = view.compression == 0.0 ? 0.0 : fabs(turned.z) > 1e-8
        ? fabs(turned.z) * psx_camera_radius(fmax(0.0, fabs(turned.x / turned.z) - PSX_CAMERA_PLANAR_EDGE)) : fabs(turned.x);
    const double depth = (turned.z + view.compression * radial) / (1.0 + view.compression);
    PsxCameraPoint result = {view.focal_x * turned.x, view.focal_y * turned.y, depth};
    return result;
}

/* A positive-denominator bound on all points of a rectangle, including the intervening Panini strips. */
static inline int psx_camera_rect_bound(PsxCameraProjection lens,double cx,double cy,double fx,double fy,PsxCameraRect *rect) {
    if (!(fx>0.0 && fy>0.0 && lens.cosine>0.0)) return 0;
    const double x0=(rect->left-cx)/fx,x1=(rect->right-cx)/fx;
    const double y0=(rect->top-cy)/fy,y1=(rect->bottom-cy)/fy;
    const double a=lens.cosine-lens.sine*y0,b=lens.cosine-lens.sine*y1;
    const double z0=fmin(a,b),z1=fmax(a,b);
    if (!(z0>0.25)) return 0;
    const double den0=z0,den1=z1+lens.compression*fmax(fabs(x0),fabs(x1))/(1.0+lens.compression);
    const double yy0=lens.cosine*y0+lens.sine,yy1=lens.cosine*y1+lens.sine;
    rect->left=cx+lens.focal_x*fmin(x0/den0,x0/den1);
    rect->right=cx+lens.focal_x*fmax(x1/den0,x1/den1);
    rect->top=120.0+lens.focal_y*fmin(yy0/den0,yy0/den1);
    rect->bottom=120.0+lens.focal_y*fmax(yy1/den0,yy1/den1);
    return isfinite(rect->left+rect->right+rect->top+rect->bottom);
}

/* Inverse rays have unit projection depth, so ray times the depth reconstructs the original camera-space point. */
static inline PsxCameraRay psx_camera_ray(PsxCameraProjection view, double x, double y) {
    const double horizontal = x / view.focal_x, vertical = y / view.focal_y;
    if (view.compression == 0.0) {
        const PsxCameraRay ray = {horizontal, vertical, 1.0};
        return psx_camera_untwist(view, ray);
    }
    const PsxCameraRay ray = {horizontal, vertical, psx_camera_inverse_depth(horizontal,view.compression)};
    return psx_camera_untwist(view, ray);
}

/* Fitting Panini to the same horizontal angle fits inside the original rectilinear frustum. Its rotated rectangle is a safe
 * envelope for the yaw-only guest's visibility walk, including the top and bottom corners. */
static inline PsxCameraBounds psx_camera_cull_bounds(double pitch, double half_vertical_tangent) {
    const double sine = sin(pitch), cosine = cos(pitch);
    const double low_depth = cosine - fabs(sine) * half_vertical_tangent;
    PsxCameraBounds bounds = {low_depth, (-cosine * half_vertical_tangent - sine) / (cosine - sine * half_vertical_tangent),
                                      (cosine * half_vertical_tangent - sine) / (cosine + sine * half_vertical_tangent)};
    return bounds;
}

/* A yaw-only opening is bounded vertically by the same envelope as the visible world. */
static inline double psx_camera_opening_edge(PsxCameraProjection view, PsxCameraBounds bounds,
                                             double tangent, double yaw, double half_width, int right) {
    const double sine = sin(yaw), cosine = cos(yaw);
    const double denominator = cosine - tangent * sine;
    if (!isfinite(denominator) || denominator <= 0.0) return right ? half_width : -half_width;
    const double turned = (tangent * cosine + sine) / denominator;
    tangent = right ? fmax(tangent, turned) : fmin(tangent, turned);
    const int upper = (right != 0) == (tangent * view.sine >= 0.0);
    const PsxCameraRay ray = {tangent, upper ? bounds.vertical_max : bounds.vertical_min, 1.0};
    const PsxCameraPoint point = psx_camera_project(view, ray);
    if (!(point.depth > 0.0) || !isfinite(point.x)) return right ? half_width : -half_width;
    double edge = point.x / point.depth;
    /* Retain the old sky tile coverage as well. A narrower portal changes the guest's packet stream. */
    if (view.compression > 0.0) {
        const PsxCameraRay turned_ray = psx_camera_turn(view, ray);
        const double half = half_width / view.focal_x;
        const double original = view.focal_x * psx_camera_inverse_depth(half, view.compression);
        if (turned_ray.z <= 0.0 || !(original > 0.0)) return right ? half_width : -half_width;
        const double u = turned_ray.x / turned_ray.z;
        const double curved = original * u * (1.0 + view.compression * psx_camera_radius(half_width / original)) /
                              (1.0 + view.compression * psx_camera_radius(u));
        edge = right ? fmax(edge, curved) : fmin(edge, curved);
    }
    return fmax(-half_width, fmin(half_width, edge));
}

static inline int psx_camera_source_rows(PsxCameraBounds bounds,double centre,double focal,int32_t *top,int32_t *bottom) {
    if(!isfinite(bounds.horizontal_scale) || bounds.horizontal_scale<=0.05 || !isfinite(bounds.vertical_min) || !isfinite(bounds.vertical_max) ||
       !isfinite(centre) || !isfinite(focal) || focal<=0.0)return 0;
    *top=(int32_t)fmax(-4096.0,fmin(0.0,floor(centre+focal*bounds.vertical_min)-2.0));
    *bottom=(int32_t)fmin(4096.0,fmax(240.0,ceil(centre+focal*bounds.vertical_max)+2.0));
    return 1;
}

static inline int psx_camera_fog_exit_visible(double pitch,double focal,double horizon,double far_depth,double ceiling) {
    if(focal<=0.0)return 1;
    const PsxCameraBounds bounds=psx_camera_cull_bounds(pitch,120.0/focal);
    if(!isfinite(bounds.horizontal_scale) || bounds.horizontal_scale<=0.05 || !isfinite(bounds.vertical_min))return 1;
    const double upper=fmax(horizon,-bounds.vertical_min*focal);
    return upper*far_depth>ceiling*focal;
}

static inline double psx_camera_sample_reciprocal(double centre,double dx,double dy,double x,double y,double sx,double sy) {
    return centre+dx*(sx-x)+dy*(sy-y);
}

#define PSX_CAMERA_SAMPLE_GLSL \
    "float camera_sample_reciprocal(float centre,vec2 gradient,vec2 pixel,vec2 position){" \
    "return centre+dot(gradient,position-pixel);}\n"

/* The same inverse projection for pixel shaders. `view` carries sin(pitch), cos(pitch), D, and a reserved component. */
#define PSX_CAMERA_STRIP_GLSL \
    "const float camera_edge=" PSX_CAMERA_GLSL_NUMBER(PSX_CAMERA_PLANAR_EDGE) ";\n" \
    "const float camera_radii[41]=float[41](" \
    "1.000000000,1.007782219,1.030776406,1.068000468,1.118033989," \
    "1.179247642,1.250000000,1.328768227,1.414213562,1.505199322," \
    "1.600781059,1.700183814,1.802775638,1.908042190,2.015564437," \
    "2.125000000,2.236067977,2.348536779,2.462214450,2.576941016," \
    "2.692582404,2.809025632,2.926174978,3.043948915,3.162277660," \
    "3.281101187,3.400367627,3.520031960,3.640054945,3.760402239," \
    "3.881043674,4.001952648,4.123105626,4.244481712,4.366062299," \
    "4.487830768,4.609772229,4.731873308,4.854121960,4.976507309," \
    "5.099019514" \
    ");\n" \
    "float camera_radius(float u){u=max(0.,abs(u)-camera_edge);float at=u*8.0;int cell=int(floor(at));" \
    "return cell<40?mix(camera_radii[cell],camera_radii[cell+1],fract(at)):length(vec2(1.0,u));}\n" \
    "float camera_strip_depth(float h,float d,int cell){float a=1.0+d,l=float(cell)/8.0;" \
    "float lo=(1.0+d*camera_radii[cell])/a,hi=(1.0+d*camera_radii[cell+1])/a;" \
    "float slope=(hi-lo)*8.0;return (1.0-h*slope)/(lo-slope*(l+camera_edge));}\n"

#define PSX_CAMERA_RAY_GLSL \
    PSX_CAMERA_STRIP_GLSL \
    "vec3 camera_ray(vec2 p, vec2 focal, vec3 view){\n" \
    "  vec2 q=p/focal; vec3 ray=vec3(q,1.0); float d=view.z;\n" \
    "  if(d>0.0 && abs(q.x)>camera_edge){float h=abs(q.x),a=1.0+d;\n" \
    "    float n=a*a-d*d*h*h,s=h-a*camera_edge;\n" \
    "    float z=n/(a-d*d*h*camera_edge+d*sqrt(max(0.,n+s*s)));\n" \
    "    int cell=int(floor(max(0.,h/max(z,0.00001)-camera_edge)*8.0));\n" \
    "    if(cell<39){z=camera_strip_depth(h,d,cell);" \
    "      if(h/z>camera_edge+float(cell+1)/8.0)z=camera_strip_depth(h,d,cell+1);}\n" \
    "    ray.z=z;}\n" \
    "  return vec3(ray.x, view.y*ray.y-view.x*ray.z, view.y*ray.z+view.x*ray.y);}\n"

#define PSX_CAMERA_VERTEX_GLSL \
    PSX_CAMERA_STRIP_GLSL \
    "uniform vec4 u_view_lens, u_view_source, u_view_target;\n" \
    "vec3 camera_point(vec2 pixel,float side){\n" \
    "  vec2 q=(pixel-u_view_source.xy)/u_view_source.zw;\n" \
    "  vec3 p=vec3(q.x,u_view_lens.y*q.y+u_view_lens.x,u_view_lens.y-u_view_lens.x*q.y);\n" \
    "  float d=u_view_lens.z, radial=d==0.0?0.0:abs(p.z)>0.00001?abs(p.z)*camera_radius(p.x/p.z):abs(p.x);\n" \
    "  float w=d>0.0 && p.z*side<=0.0?p.z:(p.z+d*side*radial)/(1.0+d);\n" \
    "  w=abs(w)<0.00001 ? (w>0.0 ? 0.00001 : -0.00001) : w;\n" \
    "  return vec3(u_view_target.xy+u_view_target.zw*p.xy/w,w);}\n" \
    "float camera_order(float order,float den){\n" \
    "  return order>-0.99999 && order<0.99999 && den!=1.0 ? max(1.0-(1.0-order)/max(0.00001,den),-1.0) : order;}\n"

#define PSX_CAMERA_SPACE_GLSL \
    PSX_CAMERA_STRIP_GLSL \
    "vec3 camera_space(vec3 p,vec4 lens){\n" \
    "  if(lens.w<0.5)return p;\n" \
    "  p=vec3(p.x,lens.y*p.y+lens.x*p.z,lens.y*p.z-lens.x*p.y);\n" \
    "  if(lens.z>0.0 && p.z<=0.0)return p;\n" \
    "  float r=lens.z==0.0?0.0:abs(p.z)>0.00001?abs(p.z)*camera_radius(p.x/p.z):abs(p.x);\n" \
    "  p.z=(p.z+lens.z*r)/(1.0+lens.z); return p;}\n"

#endif
