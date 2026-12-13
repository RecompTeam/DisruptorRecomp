#include "gpu_view_projection.h"
#include "gpu_view_clip.h"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace {

void require(bool value, const char *message) {
    if (!value) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

bool equal(double a, double b) { return std::abs(a - b) < 1.0e-8; }

void test_repeated_clip_deduplication() {
    constexpr double offset=4e-13;
    const PsxViewCorner polygon[4]={{{0.5,0.5,0.0}},{{0.0,0.0,1.0}},
        {{0.5+offset,0.5-offset,0.0}},{{0.5-offset,0.5+offset,0.0}}};
    require(psx_view_equal(polygon[0],polygon[2]) && psx_view_equal(polygon[0],polygon[3]) &&
                !psx_view_equal(polygon[2],polygon[3]),
            "near-equal corner comparison need not be transitive");
    const double inside[3]={1.0,1.0,1.0};
    PsxViewCorner first[PSX_VIEW_POLYGON_MAX], second[PSX_VIEW_POLYGON_MAX];
    const int count=psx_view_clip_plane(polygon,4,inside,first);
    require(count==3 && psx_view_equal(first[0],first[count-1]),
            "one clipping plane removes only the closing corner");
    require(psx_view_clip_plane(first,count,inside,second)==2 &&
                std::memcmp(second,polygon,2*sizeof polygon[0])==0,
            "the next fully internal clipping plane still removes a newly exposed duplicate closing corner");
}

void test_damage_bounds() {
    for (double pitch : {-0.5, -0.2, 0.0, 0.2, 0.5}) {
        for (double compression : {0.0, 0.25, 0.5}) {
            const auto lens=psx_camera_projection(pitch,128.0,160.0,160.0,compression);
            const double cy=120.0+160.0*std::tan(pitch);
            for (const PsxCameraRect source : {PsxCameraRect{40,30,100,85}, PsxCameraRect{140,60,230,180},
                                               PsxCameraRect{225,130,340,250}}) {
                auto bound=source;
                if(!psx_camera_rect_bound(lens,160.0,cy,128.0,160.0,&bound))continue;
                for(int row=0;row<=16;++row)for(int column=0;column<=16;++column) {
                    const double x=source.left+(source.right-source.left)*column/16.0;
                    const double y=source.top+(source.bottom-source.top)*row/16.0;
                    const auto point=psx_camera_project(lens,{(x-160.0)/128.0,(y-cy)/160.0,1.0});
                    const double px=160.0+point.x/point.depth,py=120.0+point.y/point.depth;
                    require(px>=bound.left-1e-8 && px<=bound.right+1e-8 && py>=bound.top-1e-8 && py<=bound.bottom+1e-8,
                            "the damage envelope includes every projected interior point");
                }
            }
        }
    }
}

void test_planar_centre_and_wings() {
    const PsxCameraRay central[3] = {{-.85, .2, 1.}, {.85, .2, 1.}, {0., -.4, 1.}};
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    require(psx_view_split_triangle(central, 1.7, 1., pieces) == -1, "a central triangle stays uncut");
    const PsxCameraRay crossing[3] = {{-.85, .2, 1.}, {.90, .2, 1.}, {0., -.4, 1.}};
    require(psx_view_split_triangle(crossing, 1.7, 1., pieces) > 3, "a triangle entering a wing still splits");
    constexpr double focal = 128.0;
    for (double width : {160.0, 213.333333, 280.0, 426.666667}) {
        const auto compression = psx_camera_compression(PSX_CAMERA_PANINI, width, focal);
        const auto lens = psx_camera_projection(0.0, focal, focal, width, compression);
        const auto centre = psx_camera_project(lens, {0, 0.6, 1});
        double last = -width - 1.0;
        for (int step = -1024; step <= 1024; ++step) {
            const double tangent = (step / 1024.0) * width / focal;
            const auto point = psx_camera_project(lens, {tangent, 0.6, 1});
            const double x = point.x / point.depth;
            require(x > last && std::abs(x) <= width + 1e-8, "no folds or overshoot in the peripheral strips");
            if (std::abs(tangent) <= 0.875)
                require(equal(point.y / point.depth, centre.y), "a horizontal seam stays straight through the central view");
            const auto ray = psx_camera_ray(lens, x, point.y / point.depth);
            require(equal(ray.x / ray.z, tangent) && equal(ray.y / ray.z, 0.6),
                    "the sky and lighting recover the same ray across strip boundaries");
            last = x;
        }
        const auto penultimate = psx_camera_project(lens, {width / focal - .01, 0., 1.});
        require(width - penultimate.x / penultimate.depth < .01 * focal, "outer strips still compress edge magnification");
    }
}

void test_sky_opening_projection() {
    constexpr double pi = 3.14159265358979323846;
    constexpr double half_width = 160.0;
    for (double focal_y : {128.0, 160.0, 188.0}) {
        for (double aspect : {4.0 / 3.0, 16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0}) {
            const double focal_x = focal_y * (4.0 / 3.0) / aspect;
            for (double angle : {-30.9375, -18.0, 0.0, 18.0, 30.9375}) {
                const double pitch = angle * pi / 180.0;
                const auto bounds = psx_camera_cull_bounds(pitch, 120.0 / focal_y);
                for (int mode : {PSX_CAMERA_PERSPECTIVE, PSX_CAMERA_PANINI}) {
                    const auto view = psx_camera_projection(pitch, focal_x, focal_y, half_width,
                        psx_camera_compression(mode, half_width, focal_x));
                    for (double yaw : {-pi / 32.0, -0.03, 0.0, 0.03, pi / 32.0}) {
                        for (double first : {-1.2, -0.4, 0.1, 0.6}) {
                            const double last = first + 0.5;
                            const double left = psx_camera_opening_edge(view, bounds, first, yaw, half_width, 0);
                            const double right = psx_camera_opening_edge(view, bounds, last, yaw, half_width, 1);
                            for (int row = -4; row <= 4; ++row) {
                                for (int column = -8; column <= 8; ++column) {
                                    const double x = half_width * column / 8;
                                    const auto ray = psx_camera_ray(view, x, 120.0 * row / 4);
                                    const double source_x = std::cos(yaw) * ray.x - std::sin(yaw) * ray.z;
                                    const double source_z = std::sin(yaw) * ray.x + std::cos(yaw) * ray.z;
                                    if (source_z <= 0.0 || source_x / source_z < first || source_x / source_z > last) continue;
                                    require(x >= left - 1e-8 && x <= right + 1e-8,
                                            "a clear sky opening covers every visible ray within its guest yaw interval");
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    const double focal_x = 128.0 * 0.75;
    const auto view = psx_camera_projection(0.0, focal_x, 128.0, half_width, 0.5);
    require(half_width + psx_camera_opening_edge(view, psx_camera_cull_bounds(0.0, 120.0 / 128.0),
                (204.0 - half_width) / focal_x, 0.0, half_width, 1) > 213.0,
            "the Training window needs more than its old four-pixel margin at maximum FOV");
}

void test_camera_frame_pose() {
    PsxCameraFrameLatch latch{};
    psx_camera_frame_reset(&latch);
    const PsxCameraFramePose first{1.25, 94.0162659, 0.8, PSX_CAMERA_PANINI};
    const PsxCameraFramePose next{0.5, 108.4073944, 0.9, PSX_CAMERA_PERSPECTIVE};
    const PsxCameraFramePose last{-0.25, 120.0, 1.0, PSX_CAMERA_LEGACY};
    require(psx_camera_frame_request(&latch, first), "a pose before the first clear is published immediately");
    psx_camera_frame_store(&latch, 0, 0, latch.next);
    psx_camera_frame_select(&latch, 0, 0);
    require(!psx_camera_frame_request(&latch, next) && psx_camera_pose_equal(latch.draw, first),
            "the next guest camera cannot move polygons in the already cleared framebuffer band");
    require(!psx_camera_frame_select(&latch, 0, 100) && psx_camera_pose_equal(latch.draw, first),
            "a different draw area in the same frame keeps its original pitch, yaw, FoV and mode");
    psx_camera_frame_store(&latch, 0, 240, latch.next);
    require(psx_camera_frame_select(&latch, 0, 240) && psx_camera_pose_equal(latch.draw, next),
            "the other complete frame starts with the pending view");
    require(!psx_camera_frame_request(&latch, last) && psx_camera_pose_equal(latch.draw, next),
            "even a projection-mode change waits for the next clear");
    require(psx_camera_frame_select(&latch, 0, 0) && psx_camera_pose_equal(latch.draw, first),
            "late packets for the opposite band recover its pose instead of the newest request");
    psx_camera_frame_store(&latch, 0, 0, latch.next);
    require(psx_camera_frame_select(&latch, 0, 0) && psx_camera_pose_equal(latch.draw, last),
            "reusing a framebuffer band replaces exactly its previous camera");
    const PsxCameraFramePose legacy{0.0, 110.0, 1.0, PSX_CAMERA_LEGACY};
    require(!psx_camera_frame_request(&latch, legacy) && psx_camera_pose_equal(latch.draw, last),
            "the old projection also keeps one horizon until the wide frame is cleared");
    psx_camera_frame_store(&latch, 0, 0, latch.next);
    require(psx_camera_frame_select(&latch, 0, 0) && psx_camera_pose_equal(latch.draw, legacy),
            "the next Legacy frame uses the changed horizon without altering its projection math");
    require(!psx_camera_frame_request(&latch, first) && psx_camera_pose_equal(latch.draw, legacy),
            "switching back to a physical mode retains the cleared frame until it is redrawn");
    psx_camera_frame_copy(&latch, 0, 240, 320, 0, 1);
    require(psx_camera_frame_select(&latch, 320, 0) && psx_camera_pose_equal(latch.draw, next),
            "a copied framebuffer carries the source pose even to a different base");
    require(psx_camera_frame_resize(&latch, 320, 0, 320, 0.75, 1) && psx_camera_pose_equal(latch.draw, first) &&
                !psx_camera_frame_find(&latch, 0, 0) && !psx_camera_frame_find(&latch, 0, 240),
            "newly allocated presentation surfaces cannot inherit old frame bindings");
    psx_camera_frame_store(&latch, 0, 0, first);
    require(psx_camera_frame_resize(&latch, 320, 0, 320, 0.375, 1) && !psx_camera_frame_find(&latch, 0, 0),
            "the horizontal lens changes even when the size of the squash surface does not");
    psx_camera_frame_store(&latch, 0, 0, first);
    require(psx_camera_frame_resize(&latch, 320, 0, 320, 0.375, 2) && !psx_camera_frame_find(&latch, 0, 0),
            "switching the backend also drops old framebuffer bindings");
}

void test_camera_frame_metadata() {
    PsxCameraFrameLatch latch{};
    psx_camera_frame_reset(&latch);
    PsxCameraPresentBand surface[2]{};
    require(psx_camera_is_frame_band(0, 240) && psx_camera_is_frame_band(240, 240) &&
                !psx_camera_is_frame_band(0, 239) && !psx_camera_is_frame_band(273, 240),
            "a 240-row mirror clear has the same frame-boundary rule on both sides");
    const PsxCameraFramePose first{0.0, 94.0, 0.8, PSX_CAMERA_PANINI};
    const PsxCameraFramePose second{0.0, 108.0, 0.8, PSX_CAMERA_PANINI};
    psx_camera_frame_store(&latch, 0, 16, first);
    psx_camera_present_store(surface, {1, 16, 240, first.mode, -26.0f, 96.0f, 128.0f, 16, 100u, 0});
    psx_camera_frame_store(&latch, 0, 240, second);
    psx_camera_present_store(surface, {1, 240, 240, second.mode, -12.0f, 96.0f, 128.0f, 240, 101u, 1});
    const auto *draw = psx_camera_frame_find(&latch, 0, 240);
    const auto *shown = psx_camera_present_find(surface, 240);
    require(draw && shown && shown->material_clock == 101u && equal(draw->pose.centre_y, shown->horizon + 120.0) &&
                !psx_camera_frame_find(&latch, 0, 16) && !psx_camera_present_find(surface, 16),
            "overlapping framebuffer bands invalidate both the CPU and presented view's old pose");
    require(psx_camera_present_covers(*shown, 240, 240) && !psx_camera_present_covers(*shown, 256, 224) &&
                psx_camera_present_contains(*shown, 256, 224) &&
                !psx_camera_present_covers(*shown, 239, 240) && !psx_camera_present_covers(*shown, 240, 241),
            "cropped colour can be shown, but only the full source projection can reconstruct depth");
    psx_camera_frame_copy(&latch, 0, 240, 0, 0, 1);
    PsxCameraPresentBand copied = *shown;
    copied.projection_top -= copied.top;
    copied.top = 0;
    psx_camera_present_store(surface, copied);
    require(psx_camera_frame_find(&latch, 0, 0) && psx_camera_present_find(surface, 0) &&
                psx_camera_frame_find(&latch, 0, 240) && psx_camera_present_find(surface, 240),
            "successful copies keep both disjoint 240-row bands");
    require(psx_camera_present_find(surface, 0)->material_clock == 101u &&
                psx_camera_present_find(surface, 240)->material_clock == 101u,
            "a copied colour band keeps the source's animation clock");
    require(psx_camera_present_find(surface, 0)->teleport_warp && psx_camera_present_find(surface, 240)->teleport_warp,
            "both copies of a teleport band carry the warp state");
    psx_camera_frame_copy(&latch, 0, 240, 0, 0, 0);
    psx_camera_present_forget(surface, 0, 240);
    require(!psx_camera_frame_find(&latch, 0, 0) && !psx_camera_present_find(surface, 0) &&
                psx_camera_frame_find(&latch, 0, 240) && psx_camera_present_find(surface, 240),
            "a refused copy invalidates only the affected destination rather than publishing false camera metadata");
    require(!psx_camera_present_covers(PsxCameraPresentBand{}, 0, 240),
            "a missing camera binding cannot enable depth or geometry reconstruction");
    psx_camera_frame_store(&latch, 0, 0, first);
    psx_camera_present_forget(surface, 0, 240);
    require(psx_camera_frame_find(&latch, 0, 0) && !psx_camera_present_find(surface, 0) &&
                !psx_camera_present_contains(PsxCameraPresentBand{}, 0, 240),
            "a queued clear alone cannot authorize presenting the wide image after the backend refuses it");
    psx_camera_present_store(surface, {1, 0, 240, first.mode, -26.0f, 96.0f, 128.0f, 0, 102u, 0});
    const auto *normal = psx_camera_present_find(surface, 0);
    require(normal && psx_camera_present_covers(*normal, 0, 240) && !normal->teleport_warp &&
                psx_camera_present_find(surface, 240)->teleport_warp,
            "an ordinary clear removes the warp state only for the new band");
    require(!psx_camera_present_note_projection(surface, 240, 240, 240) &&
                psx_camera_present_note_projection(surface, 248, 224, 248),
            "only a changed projection invalidates consumers' cached band data");
    const auto *offset = psx_camera_present_find(surface, 240);
    require(offset && psx_camera_present_contains(*offset, 240, 240) &&
                !psx_camera_present_covers(*offset, 240, 240),
            "an actual draw using a shifted origin makes depth reconstruction unsafe even for an exact-sized frame");
    require(!psx_camera_present_note_projection(surface, 240, 240, 240) && offset->projection_top == -1,
            "returning to the old offset does not revalidate an invalidated band");
    PsxCameraPresentBand shifted[2]{};
    psx_camera_present_store(shifted, {1, 0, 240, first.mode, -26.0f, 96.0f, 128.0f, 8, 0u, 0});
    PsxCameraPresentBand moved = *psx_camera_present_find(shifted, 0);
    moved.projection_top += 240;
    moved.top = 240;
    psx_camera_present_store(shifted, moved);
    const auto *moved_band = psx_camera_present_find(shifted, 240);
    require(moved_band && moved_band->top == 240 && moved_band->projection_top == 248 &&
                !psx_camera_present_note_projection(shifted, 240, 240, 248),
            "a copied band retains the projection's nonzero offset from its first row");
    psx_camera_frame_forget(&latch, 0, 0, 64);
    psx_camera_present_forget(surface, 0, 64);
    require(psx_camera_frame_find(&latch, 0, 0) && psx_camera_present_find(surface, 0),
            "a partial clear inside the band does not replace its camera");
    require(psx_camera_present_find(surface, 0)->material_clock == 102u,
            "a partial draw cannot restart the animation clock");
    psx_camera_frame_forget(&latch, 0, 0, 480);
    psx_camera_present_forget(surface, 0, 480);
    require(!psx_camera_frame_find(&latch, 0, 0) && !psx_camera_frame_find(&latch, 0, 240) &&
                !psx_camera_present_find(surface, 0) && !psx_camera_present_find(surface, 240),
            "a 480-row clear retires both previous frame bindings on both sides");
}

}  // namespace

int main() {
    const double depths[] = {1,3,2}, gradient[] = {0,1,0}, uv[] = {16,80,40};
    const PsxViewCorner midpoint = {{.5,.5,0}};
    const PsxViewCorner affine = psx_view_affine_weights(midpoint,depths);
    require(equal(psx_view_mix(affine,gradient),.75) && equal(psx_view_mix(affine,uv),64) &&
            equal(psx_view_mix(midpoint,uv),48), "split edges preserve affine and perspective texture coordinates");
    test_planar_centre_and_wings();
    test_camera_frame_pose();
    test_camera_frame_metadata();
    test_sky_opening_projection();
    test_damage_bounds();
    test_repeated_clip_deduplication();
    constexpr double pi = 3.14159265358979323846;
    for (double focal : {128.0, 160.0, 188.0}) {
        for (double aspect : {4.0 / 3.0, 16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0}) {
            const double half_width = 120.0 * aspect;
            for (double angle : {-30.9375, -18.0, 0.0, 18.0, 30.9375}) {
                const double pitch = angle * pi / 180.0;
                for (double compression : {0.0, 0.25, 0.5, 1.0}) {
                    const auto view = psx_camera_projection(pitch, focal, focal, half_width, compression);
                    const auto bounds = psx_camera_cull_bounds(pitch, 120.0 / focal);
                    int32_t top=0,bottom=240;
                    require(psx_camera_source_rows(bounds,120.0+focal*std::tan(pitch),focal,&top,&bottom),
                            "the capture projection has finite conservative source rows");
                    require(bounds.horizontal_scale > 0.0, "the supported view stays in front of the guest camera");
                    const auto centre = psx_camera_ray(view, 0, 0);
                    require(equal(centre.x, 0) && equal(centre.y / centre.z, -std::tan(pitch)), "the centre ray follows the unchanged aim slope");
                    for (int row = -6; row <= 6; ++row) {
                        for (int column = -8; column <= 8; ++column) {
                            const double x = half_width * column / 8, y = 120.0 * row / 6;
                            const auto ray = psx_camera_ray(view, x, y);
                            const auto point = psx_camera_project(view, ray);
                            require(equal(point.depth, 1.0) && equal(point.x, x) && equal(point.y, y), "projection and reconstruction round trip");
                            require(ray.z > 0 && std::abs(ray.x / ray.z) <= half_width / focal / bounds.horizontal_scale + 1e-8 &&
                                        ray.y / ray.z >= bounds.vertical_min - 1e-8 && ray.y / ray.z <= bounds.vertical_max + 1e-8,
                                    "the guest culling envelope contains every displayed ray");
                            const double source_y=120.0+focal*(std::tan(pitch)+ray.y/ray.z);
                            require(source_y>=top && source_y<=bottom,"source-row rejection keeps every visible ray");
                        }
                    }
                    const auto edge = psx_camera_ray(view, half_width, 0.0);
                    const auto turned = psx_camera_turn(view, edge);
                    require(equal(turned.x / turned.z, half_width / focal), "Panini preserves the nominal horizontal angle");
                }
            }
        }
    }
    const auto neutral = psx_camera_projection(0.0, 160.0, 160.0, 160.0, 0.0);
    require(psx_camera_compression(PSX_CAMERA_PANINI,427.0,128.0)==0.5 &&
                psx_camera_compression(PSX_CAMERA_PANINI,560.0,128.0)==0.0,
            "unsupported source strip ranges fall back to perspective instead of dropping auxiliary meshes");
    const double pitch=18.0*pi/180.0, horizon=120.0+160.0*std::tan(pitch);
    require(horizon*1000.0<1200.0*160.0 && psx_camera_fog_exit_visible(pitch,160.0,horizon,1000.0,1200.0),
            "the upper ray of the rotated camera can exit the night fog beyond the legacy horizon");
    const auto original = psx_camera_project(neutral, {2, 3, 4});
    require(equal(original.x, 320) && equal(original.y, 480) && equal(original.depth, 4), "neutral projection is the original perspective");
    const PsxCameraRay triangle[3] = {{-2.0,-0.5,1.0},{2.0,-0.3,1.0},{0.5,0.9,1.0}};
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    int reuse[PSX_VIEW_PIECES_MAX];
    const int count=psx_view_split_triangle_reuse(triangle,2.5,1.0,pieces,reuse);
    PsxViewCorner plain[PSX_VIEW_PIECES_MAX];
    const int plain_count=psx_view_split_triangle(triangle,2.5,1.0,plain);
    require(count>0 && count==plain_count && std::memcmp(pieces,plain,(size_t)count*sizeof pieces[0])==0,
            "corner reuse does not change the split output");
    int repeated=0;
    for(int i=0;i<count;++i) {
        if(reuse[i]<0)continue;
        require(reuse[i]<i && std::memcmp(pieces+i,pieces+reuse[i],sizeof pieces[i])==0,
                "a reused fan corner has exactly the same barycentric weights as its earlier corner");
        ++repeated;
    }
    require(repeated>0,"long-wall strips contain reusable fan corners");
    require(count>3 && count%3==0,"a long wall is divided along common projection strips");
    const double xs[3]={triangle[0].x,triangle[1].x,triangle[2].x};
    for(int i=0;i<count;i+=3) {
        double min_x=psx_view_mix(pieces[i],xs),max_x=min_x;
        for(int j=0;j<3;++j) {
            const double x=psx_view_mix(pieces[i+j],xs);
            min_x=std::min(min_x,x);max_x=std::max(max_x,x);
            const auto& weights=pieces[i+j].weights;
            require(equal(weights[0]+weights[1]+weights[2],1.0),"cut vertices remain on the original triangle");
        }
        require(max_x-min_x<=1.0/PSX_CAMERA_STRIPS_PER_UNIT+1e-8,"each piece uses one projective strip");
    }
    const auto panini=psx_camera_projection(0.0,128.0,128.0,128.0*5.0/3.0,0.5);
    for(double x=-3.0;x<3.0;x+=0.001) {
        const double exact_radius=std::hypot(1.0,x);
        require(std::abs(psx_camera_radius(x)-exact_radius)<0.002,"strip approximation has a bounded radial error");
    }
    const PsxCameraRay left{1.01,-0.4,1.0},right{1.11,0.7,1.0};
    const auto a=psx_camera_project(panini,left),b=psx_camera_project(panini,right);
    for(double share=0.0;share<=1.0;share+=0.05) {
        const auto m=psx_camera_project(panini,{left.x+(right.x-left.x)*share,left.y+(right.y-left.y)*share,1.0});
        const double dx=b.x/b.depth-a.x/a.depth,dy=b.y/b.depth-a.y/a.depth;
        require(std::abs(dx*(m.y/m.depth-a.y/a.depth)-dy*(m.x/m.depth-a.x/a.depth))<1e-8,
                "a T-junction inside a strip lies on exactly the same projected edge");
    }
    const PsxCameraRay crossing[3]={{-1.0,-0.2,1.0},{1.0,0.2,1.0},{0.04,-0.1,-0.2}};
    const int clipped=psx_view_split_triangle(crossing,1.8,1.0,pieces);
    require(clipped>0,"the visible part of a triangle crossing the view plane survives");
    const double depth[3]={1.0,1.0,-0.2};
    for(int i=0;i<clipped;++i)require(psx_view_mix(pieces[i],depth)>=-1e-9,"the turned view plane clips signed corners");
}
