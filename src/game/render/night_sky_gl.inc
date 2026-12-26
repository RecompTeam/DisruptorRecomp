#include "host_time.h"
#include "game/render/night_terrain_cache.h"
#include "game/render/sky_panorama_source.inc"

enum { NIGHT_BLOCK_VERTICES = 3 * 16 };
typedef struct {
    double centre[3], radius[3];
} NightBlock;

typedef struct {
    GLuint program, texture, vao;
    GLuint geometry, buffer, mesh_vao;
    GLuint aux_vao, aux_window_vao, aux_vbo, aux_window_vbo;
    CameraBatchBuffer aux;
    NightTerrainCache terrain;
    NightBlock *blocks;
    int block_area, block_count;
    int projected_area, projected_count, projected_solid;
    float projected_eye[3], projected_yaw;
    double projected_x, projected_y;
    int projected_fog_cull;
    PsxCameraProjection projected_lens;
    GLint transform, projection, geometry_lens;
    float outdoor_exposure;
    GLint frame, heading, focal_y, fog, surface, sky_eye, sky_projection, smoke, lens, lens_focal;
    GLint supplied_window, supplied_smoke, supplied_terrain;
    CloudUniforms clouds;
    int loaded, ready, smoke_loaded, embedded;
} NightRenderer;


#define TRITON_FOG_COLOR "vec3(4.,5.,6.)/31."
#define TRITON_SKY_SHARE \
    "float sky_share(float elevation, float outdoors){" \
    "return smoothstep(mix(-0.02,0.12,outdoors),mix(0.18,0.42,outdoors),elevation);}"

static NightRenderer s_night_game, s_night_between, s_chemical_game, s_chemical_between, s_rooftops_game, s_rooftops_between;
static SharedSkyTexture s_night_shared[SKY_ROOFTOPS + 1];
typedef enum { NIGHT_PRESERVE_STATE, NIGHT_TEMPORAL_STATE, NIGHT_TEMPORAL_DEPTH } NightDrawState;

static void night_forget(NightRenderer *night) {
    free(night->blocks);
    free(night->terrain.source);
    camera_batch_release(&night->aux);
    memset(night,0,sizeof *night);
}

static int night_upload_terrain(void *context, const PsxNightVertex *vertices, int count) {
    NightRenderer *night = (NightRenderer *)context;
    if (!night->geometry || !wide_transfer_ready()) return 0;
    if (!night->mesh_vao) p_glGenVertexArrays(1, &night->mesh_vao);
    if (!night->buffer) p_glGenBuffers(1, &night->buffer);
    if (!night->mesh_vao || !night->buffer) return 0;
    GLint buffer = 0;
    glGetIntegerv(0x8894, &buffer);
    p_glBindVertexArray(night->mesh_vao);
    p_glBindBuffer(PSXGL_ARRAY_BUFFER, night->buffer);
    p_glBufferData(PSXGL_ARRAY_BUFFER, (ptrdiff_t)((size_t)count * sizeof(*vertices)), vertices, 0x88E4);
    p_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(*vertices), (void *)offsetof(PsxNightVertex, position));
    p_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(*vertices), (void *)offsetof(PsxNightVertex, uv));
    p_glVertexAttribPointer(2, 2, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(*vertices), (void *)offsetof(PsxNightVertex, clut));
    p_glEnableVertexAttribArray(0); p_glEnableVertexAttribArray(1); p_glEnableVertexAttribArray(2);
    const int uploaded = wide_transfer_succeeded();
    p_glBindBuffer(PSXGL_ARRAY_BUFFER, (GLuint)buffer);
    p_glBindVertexArray(night->vao);
    return uploaded;
}

static void night_reset(void) {
    /* The sharing contexts have already been destroyed. */
    for (int sky = NIGHT_TERRAIN; sky <= SKY_ROOFTOPS; ++sky) sky_texture_forget(&s_night_shared[sky]);
    cloud_reset();
    night_forget(&s_rooftops_game);night_forget(&s_rooftops_between);
    night_forget(&s_chemical_game);night_forget(&s_chemical_between);
    night_forget(&s_night_game);night_forget(&s_night_between);
}

static int night_aux_bind(NightRenderer *night,int count,int stride,int material) {
    if(count<=0 || (size_t)count>PTRDIFF_MAX/((size_t)stride*sizeof(float)) || !wide_transfer_ready())return 0;
    GLuint *vao=stride==3?&night->aux_window_vao:&night->aux_vao;
    GLuint *buffer=stride==3?&night->aux_window_vbo:&night->aux_vbo;
    if(!*vao)p_glGenVertexArrays(1,vao);
    if(!*buffer)p_glGenBuffers(1,buffer);
    if(!*vao || !*buffer)return 0;
    GLint prior = 0;
    glGetIntegerv(0x8894,&prior);
    p_glBindVertexArray(*vao);p_glBindBuffer(PSXGL_ARRAY_BUFFER,*buffer);
    p_glBufferData(PSXGL_ARRAY_BUFFER,(ptrdiff_t)count*stride*sizeof(float),night->aux.vertices,PSXGL_STREAM_DRAW);
    p_glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,stride*sizeof(float),0);p_glEnableVertexAttribArray(0);
    if(stride>3){
        p_glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,stride*sizeof(float),(void *)(3*sizeof(float)));p_glEnableVertexAttribArray(1);
        p_glVertexAttribPointer(2,material,GL_FLOAT,GL_FALSE,stride*sizeof(float),(void *)((stride==9?7:5)*sizeof(float)));p_glEnableVertexAttribArray(2);
        if(stride==9){p_glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,stride*sizeof(float),(void *)(5*sizeof(float)));p_glEnableVertexAttribArray(3);}
    }
    const int uploaded=wide_transfer_succeeded();
    p_glBindBuffer(PSXGL_ARRAY_BUFFER,(GLuint)prior);
    return uploaded;
}

static PsxCameraRay night_camera_point(const float position[3],const float eye[3],float sine,float cosine) {
    const double x=(double)position[0]-eye[0],z=(double)position[2]-eye[2];
    return (PsxCameraRay){x*sine-z*cosine,(double)eye[1]-position[1],x*cosine+z*sine};
}

static int night_window_mesh(NightRenderer *night,const float eye[3],float yaw,PsxCameraProjection lens,double half_x,double half_y) {
    const float rim[6][2]={{11776,12032},{11776,11808},{12064,11648},{12448,11648},{12736,11808},{12736,12032}};
    const int corner[6]={0,1,2,2,1,3};
    const float sine=sinf(yaw),cosine=cosf(yaw);
    int count=0;
    for(int side=0;side<5;++side){
        const float *a=rim[side],*b=rim[side+1];
        if((eye[0]-a[0])*(a[1]-b[1])+(eye[2]-a[1])*(b[0]-a[0])<0.0f)continue;
        for(int face=0;face<2;++face){
            float triangle[9];PsxCameraRay points[3];
            for(int i=0;i<3;++i){
                const int k=corner[face*3+i];const float *end=(k&1)?b:a;
                const float position[3]={end[0],k<2?1408.0f:1664.0f,end[1]};
                points[i]=night_camera_point(position,eye,sine,cosine);
                triangle[i*3]=(float)points[i].x;triangle[i*3+1]=(float)points[i].y;triangle[i*3+2]=(float)points[i].z;
            }
            if(!camera_aux_triangle(&night->aux,&count,triangle,3,3,points,lens,half_x,half_y))return -1;
        }
    }
    return count;
}

/* Keep source order, including translucent portals. Bounds belong to the immutable area, never to its camera. */
static const NightBlock *night_terrain_blocks(NightRenderer *night) {
    const NightTerrainCache *mesh = &night->terrain;
    if (night->block_area == mesh->area && night->block_count == mesh->count) return night->blocks;
    const int count = 1 + (mesh->count - 1) / NIGHT_BLOCK_VERTICES;
    NightBlock *blocks = (NightBlock *)realloc(night->blocks, (size_t)count * sizeof(*blocks));
    if (!blocks) return NULL;
    night->blocks = blocks;
    for (int i = 0; i < count; ++i) {
        const int first = i * NIGHT_BLOCK_VERTICES;
        for (int axis = 0; axis < 3; ++axis) {
            double lo = mesh->source[first].position[axis], hi = lo;
            for (int j = 1; j < NIGHT_BLOCK_VERTICES && j < mesh->count - first; ++j) {
                const double value = mesh->source[first+j].position[axis];
                if (value < lo) lo = value;
                if (value > hi) hi = value;
            }
            blocks[i].centre[axis] = (lo + hi) * 0.5;
            blocks[i].radius[axis] = (hi - lo) * 0.5;
        }
    }
    night->block_area = mesh->area;
    night->block_count = mesh->count;
    return blocks;
}

static int night_block_hidden(const NightBlock *block, const float eye[3], double sine, double cosine,
                              PsxCameraProjection lens, double half_x, double half_y) {
    const double x = block->centre[0] - eye[0], z = block->centre[2] - eye[2];
    const PsxCameraRay centre = psx_camera_turn(lens, (PsxCameraRay){
        x*sine-z*cosine, eye[1]-block->centre[1], x*cosine+z*sine});
    const double rx = block->radius[0]*fabs(sine) + block->radius[2]*fabs(cosine);
    const double rz = block->radius[0]*fabs(cosine) + block->radius[2]*fabs(sine);
    const double ry = block->radius[1]*fabs(lens.cosine) + rz*fabs(lens.sine);
    const double far_z = centre.z + rz*fabs(lens.cosine) + block->radius[1]*fabs(lens.sine);
    /* Two extra strips enclose the splitter's rounded limits. Leave a world unit at every boundary. */
    return far_z < -1.0 || fabs(centre.x) > rx + 1.0 + fmax(0.0,far_z)*(half_x+2.0/PSX_CAMERA_STRIPS_PER_UNIT) ||
           fabs(centre.y) > ry + 1.0 + fmax(0.0,far_z)*(half_y+0.02);
}

static int night_terrain_mesh(NightRenderer *night,const float eye[3],float yaw,PsxCameraProjection lens,
                              double half_x,double half_y,int fog_cull,int *solid) {
    const NightTerrainCache *mesh = &night->terrain;
    if(!night_terrain_source_ready(mesh) || mesh->count%3 || mesh->solid_count%3)return -1;
    const float sine=sinf(yaw),cosine=cosf(yaw);
    const double cells = half_x * PSX_CAMERA_STRIPS_PER_UNIT;
    const NightBlock *blocks = floor(cells) - floor(-cells) + 3 <= PSX_VIEW_STRIP_MAX ?
        night_terrain_blocks(night) : NULL;
    int count=0;*solid=0;
    for(int first=0;first<mesh->count;first+=3){
        if (blocks && first % NIGHT_BLOCK_VERTICES == 0 &&
            night_block_hidden(&blocks[first / NIGHT_BLOCK_VERTICES], eye, sine, cosine, lens, half_x, half_y)) {
            first += NIGHT_BLOCK_VERTICES - 3;
            continue;
        }
        if(fog_cull && first<mesh->solid_count && night_terrain_below_eye(mesh->source+first,eye[1]))continue;
        float triangle[3*9];PsxCameraRay points[3];
        for(int i=0;i<3;++i){
            const PsxNightVertex *v=&mesh->source[first+i];
            memcpy(&triangle[i*9],v->position,3*sizeof(float));memcpy(&triangle[i*9+3],v->uv,2*sizeof(float));
            // Translucent faces encode per-corner opacity coordinates in clut, rather than a palette.
            triangle[i*9+5]=v->page==0xFFFFu?(float)(v->clut&1u):0.0f;
            triangle[i*9+6]=v->page==0xFFFFu?(float)(v->clut>>1):0.0f;
            triangle[i*9+7]=(float)v->clut;triangle[i*9+8]=(float)v->page;
            points[i]=night_camera_point(v->position,eye,sine,cosine);
        }
        if(!camera_aux_triangle(&night->aux,&count,triangle,9,7,points,lens,half_x,half_y))return -1;
        if(first<mesh->solid_count)*solid=count;
    }
    return count;
}

typedef struct {
    int window_count, terrain_count, solid_count;
} NightTerrainFrame;

static int night_prepare_terrain_frame(NightRenderer *night, const float eye[3], float yaw, PsxCameraProjection lens,
                                       double half_x, double half_y, int fog_cull, int has_windows, int needs_terrain,
                                       GLuint vram, NightTerrainFrame *frame) {
    if (needs_terrain && (!vram || !night->geometry || !night->mesh_vao || !night->buffer)) return 0;
    frame->window_count = has_windows ? 30 : 0;
    frame->terrain_count = needs_terrain ? night->terrain.count : 0;
    frame->solid_count = needs_terrain ? night->terrain.solid_count : 0;
    if (lens.compression <= 0.0) return 1;
    if (!night_terrain_source_ready(&night->terrain)) return 0;

    if (has_windows) {
        frame->window_count = night_window_mesh(night, eye, yaw, lens, half_x, half_y);
        if (frame->window_count < 0 || (frame->window_count && !night_aux_bind(night, frame->window_count, 3, 0))) return 0;
    }
    /* The balcony fade can stay active after its last visible window has left the frustum. */
    fog_cull = fog_cull && frame->window_count == 0;
    if (needs_terrain) {
        /* Only the window buffer can change between uses of this terrain VAO. */
        if (night->projected_area == night->terrain.area && night->projected_area > 0 &&
            night->projected_fog_cull == fog_cull &&
            !memcmp(eye, night->projected_eye, sizeof night->projected_eye) && yaw == night->projected_yaw &&
            half_x == night->projected_x && half_y == night->projected_y && !memcmp(&lens, &night->projected_lens, sizeof lens)) {
            frame->terrain_count = night->projected_count;
            frame->solid_count = night->projected_solid;
            return 1;
        }
        night->projected_area = 0;
        frame->terrain_count = night_terrain_mesh(night, eye, yaw, lens, half_x, half_y, fog_cull, &frame->solid_count);
        if (frame->terrain_count < 0 || (frame->terrain_count && !night_aux_bind(night, frame->terrain_count, 9, 2))) return 0;
        night->projected_area = night->terrain.area;
        night->projected_count = frame->terrain_count;
        night->projected_solid = frame->solid_count;
        memcpy(night->projected_eye, eye, sizeof night->projected_eye);
        night->projected_yaw = yaw;
        night->projected_x = half_x;
        night->projected_y = half_y;
        night->projected_fog_cull = fog_cull;
        night->projected_lens = lens;
    }
    return 1;
}

static NightView night_view(int color, int height, int top) {
    NightView result = {-1, {0}};
    result.smoke_tick = -1;
    if (height != 240) return result;
#ifndef PSX_DISABLE_FRAME_INTERPOLATION
    if (s_interp_enabled && s_interp_blend_mode == 2) result.draw_heading = psx_game_draw_heading(top) + 1;
#endif
    const int enhanced = psx_game_enhanced_skyboxes();
    if (enhanced)
        result.atmosphere = psx_game_sky_atmosphere_view(top, &result.atmosphere_yaw, &result.atmosphere_tick,
                                                       &result.atmosphere_clut_x, &result.atmosphere_clut_y);
    if (color == 0x18A4 && enhanced)
        result.view = psx_game_night_sky_view(top, result.camera, &result.balcony);
    if (color == 0x1A76) {
        result.view = psx_game_chemical_sky_view(top, result.camera, &result.smoke_tick);
        if (!enhanced && result.smoke_tick < 0) result.view = -1;
    }
    if (color == 0x49EF && enhanced) result.view = psx_game_rooftops_sky_view(top, result.camera);
    if ((result.atmosphere == 0 || result.atmosphere == 4) &&
        psx_game_jupiter_deck_view(top,result.camera,&result.atmosphere_yaw,&result.atmosphere_tick)) {
        if (!result.atmosphere) result.atmosphere_clut_x = result.atmosphere_clut_y = -1;
        result.atmosphere = 4;
    }
    return result;
}

#include "game/render/factory_smoke_gl.inc"

static int night_prepare_smoke(NightRenderer *night) {
    if (!night->smoke_loaded) {
        night->smoke_loaded = 1;
        night->geometry = factory_smoke_program();
        if (night->geometry) {
            night->transform = p_glGetUniformLocation(night->geometry, "camera");
            night->projection = p_glGetUniformLocation(night->geometry, "project");
            night->smoke = p_glGetUniformLocation(night->geometry, "smoke");
            night->geometry_lens = p_glGetUniformLocation(night->geometry, "view_lens");
            night->supplied_smoke = p_glGetUniformLocation(night->geometry, "supplied_mesh");
            if (!night->vao) p_glGenVertexArrays(1, &night->vao);
        }
    }
    return night->geometry && night->vao;
}

static int night_smoke_elapsed(const NightView *prior, const NightView *current) {
    if (prior->smoke_tick < 0 || current->smoke_tick < 0 ||
        prior->view < 0 || current->view < 0 || prior->camera[3] != current->camera[3]) return -1;
    const uint32_t elapsed = (uint32_t)(current->smoke_tick - prior->smoke_tick);
    return elapsed <= PSX_FACTORY_SMOKE_CYCLE ? (int)elapsed : -1;
}

static int night_smoke_visible(const NightView *prior, const NightView *current, int width, int height,
                               float focal_x, float focal_y) {
    const float radians_per_unit = 6.28318530718f / 256.0f;
    const float heading = (current->view & 255) + current->yaw_fraction;
    const float previous_heading = (prior->view & 255) + prior->yaw_fraction;
    const float yaw = heading * radians_per_unit;
    const float turn = fabsf(remainderf(heading - previous_heading, 256.0f)) * radians_per_unit;
    const float sin_yaw = sinf(yaw), cos_yaw = cosf(yaw);
    const float x = 12704.0f - (float)current->camera[0], z = 3136.0f - (float)current->camera[2];
    const float depth = x * cos_yaw + z * sin_yaw, side = fabsf(x * sin_yaw - z * cos_yaw);
    const float travel = hypotf((float)current->camera[0] - (float)prior->camera[0],
                                (float)current->camera[2] - (float)prior->camera[2]);
    const float radius = 1040.0f + travel + hypotf(x, z) * turn;
    const float near_depth = fmaxf(1.0f, depth - radius), far_depth = depth + radius;
    float top = fmaxf(current->horizon, prior->horizon), bottom = fminf(current->horizon, prior->horizon) - height;
    float side_extent = width / (2.0f * focal_x);
    if (current->camera_mode != PSX_CAMERA_LEGACY) {
        const PsxCameraBounds a = psx_camera_cull_bounds(atan((current->horizon-120.0)/focal_y),height/(2.0*focal_y));
        const PsxCameraBounds b = psx_camera_cull_bounds(atan((prior->horizon-120.0)/focal_y),height/(2.0*focal_y));
        const double scale=fmin(a.horizontal_scale,b.horizontal_scale);
        if(!isfinite(scale) || scale<=0.05)return 1;
        side_extent /= (float)scale;
        top = fmaxf(top,(float)(-fmin(a.vertical_min,b.vertical_min)*focal_y));
        bottom = fminf(bottom,(float)(-fmax(a.vertical_max,b.vertical_max)*focal_y));
    }
    const float lowest_eye = fminf((float)current->camera[1], (float)prior->camera[1]);
    const float highest_eye = fmaxf((float)current->camera[1], (float)prior->camera[1]);
    const int in_fog = current->fog_end > current->fog_start && prior->fog_end > prior->fog_start &&
                       near_depth >= fmaxf(current->fog_end, prior->fog_end);
    const float highest_smoke = FACTORY_SMOKE_BASE_HEIGHT + FACTORY_SMOKE_RISE + FACTORY_SMOKE_RISE_VARIATION;
    return far_depth > 1.0f &&
           !in_fog &&
           side - radius < far_depth * side_extent &&
           (FACTORY_SMOKE_BASE_HEIGHT - highest_eye) * focal_y < fmaxf(top * near_depth, top * far_depth) &&
           (highest_smoke - lowest_eye) * focal_y > fminf(bottom * near_depth, bottom * far_depth);
}

static int night_smoke_moving(const NightView *prior,const NightView *current,int width,int height,float focal_x,float focal_y) {
    return night_smoke_elapsed(prior,current)>0 && night_smoke_visible(prior,current,width,height,focal_x,focal_y);
}

static void night_prepare_programs(NightRenderer *night, int panorama) {
    if (!night->program) night->program = build_program(
            "#version 330 core\nuniform int surface,supplied_mesh; uniform vec4 eye, projection, view_lens; layout(location=0) in vec3 mesh_position;"
            PSX_CAMERA_SPACE_GLSL
            "const vec2 rim[6]=vec2[6](vec2(11776,12032),vec2(11776,11808),vec2(12064,11648),"
            "vec2(12448,11648),vec2(12736,11808),vec2(12736,12032));"
            "const int corner[6]=int[6](0,1,2,2,1,3);"
            "void main(){if(surface==0){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
            "gl_Position=vec4(p*2.-1.,0.,1.);return;}"
            "if(supplied_mesh!=0){vec3 p=camera_space(mesh_position,view_lens);gl_Position=vec4(p.x*projection.x,p.z*projection.y+p.y*projection.z,p.z-1.,p.z);return;} vec3 point;"
            "int side=gl_VertexID/6, k=corner[gl_VertexID%6];vec2 a=rim[side], b=rim[side+1];"
            "vec2 edge=b-a; if(dot(eye.xz-a,vec2(-edge.y,edge.x))<0.){gl_Position=vec4(2.,2.,2.,1.);return;}"
            "point.xz=(k&1)==0?a:b;point.y=k<2?1408.:1664.;vec2 offset=point.xz-eye.xz;float height=point.y-eye.y;"
            "vec2 forward=vec2(cos(eye.w),sin(eye.w)); float z=dot(offset,forward);"
            "float x=dot(offset,vec2(forward.y,-forward.x));"
            "vec3 p=camera_space(vec3(x,-height,z),view_lens);"
            "gl_Position=vec4(p.x*projection.x,p.z*projection.y+p.y*projection.z,p.z-1.,p.z);}",
            panorama ?
            "#version 330 core\nuniform vec4 frame, camera, fog; uniform sampler2D sky; uniform float focal_y; out vec4 frag;"
            "uniform vec4 view_lens, view_focal;"
            PSX_CAMERA_RAY_GLSL
            PSX_DYNAMIC_SKY_GLSL
            "void main(){vec2 p=gl_FragCoord.xy/frame.w-frame.xy;"
            "float u=camera.x+atan(p.x/camera.y)/6.2831853;"
            "float rise=frame.z-p.y;"
            "vec3 ray=vec3(p.x/camera.y,-rise/focal_y,1.);"
            "float elev=atan(rise/(focal_y*length(vec2(1.,p.x/camera.y))));"
            "bool storm_sky=fog.w>1. && camera.w==0.;"
            "float cloud_angle=fog.w>1. && !storm_sky ? elev : atan(rise/focal_y);"
            "if(view_lens.w>0.5){ray=camera_ray(vec2(p.x,p.y-120.0),view_focal.xy,view_lens.xyz);"
            "u=camera.x+atan(ray.x,ray.z)/6.2831853; elev=atan(-ray.y,length(ray.xz)); cloud_angle=elev;}"
            "float share=smoothstep(camera.z-0.015,camera.z+0.27,elev);"
            "if(share<=0.){frag=vec4(fog.xyz,0.);return;}"
            "float inset=1.5/float(textureSize(sky,0).y);float v=clamp(1.-cloud_angle/1.5707963,inset,1.-inset);"
            "vec3 clouds;\n"
            "#ifndef PSX_NO_DYNAMIC_SKY\n"
            "if(u_cloud_motion.y>0.) clouds=cloud_atmosphere(cloud_world_from_view(ray)); else\n"
            "#endif\n"
            "clouds=texture(sky,vec2(u,(camera.w+v)/fog.w)).rgb;"
            "frag=vec4(mix(fog.xyz,clouds,share),0.);}" :
            "#version 330 core\nuniform vec4 frame, camera, fog; uniform sampler2D sky; uniform float focal_y; out vec4 frag;"
            "uniform vec4 view_lens, view_focal;"
            PSX_CAMERA_RAY_GLSL
            PSX_DYNAMIC_SKY_GLSL
            TRITON_SKY_SHARE
            "void main(){ vec2 p=gl_FragCoord.xy/frame.w-vec2(frame.x,frame.y);"
            "float up=frame.z-p.y;"
            "vec3 ray=vec3(p.x/camera.y,-up/focal_y,1.);"
            "float source_depth_scale=1.;"
            "if(view_lens.w>0.5){ray=camera_ray(vec2(p.x,p.y-120.0),view_focal.xy,view_lens.xyz);"
            "up=-ray.y/max(ray.z,0.0001)*focal_y;source_depth_scale=ray.z;}"
            "vec3 haze=" TRITON_FOG_COLOR ";"
            "float exitDepth=max(fog.z,1.)*focal_y/max(up,0.0001);"
            "if(camera.w<=0. && fog.y>fog.x && exitDepth>=fog.y){frag=vec4(haze,0.);return;}"
            "float elev=view_lens.w>0.5?atan(-ray.y,length(ray.xz)):atan(up/(focal_y*length(vec2(1.,p.x/camera.y))));"
            "float u=camera.x+(view_lens.w>0.5?atan(ray.x,ray.z):atan(p.x/camera.y))/6.2831853;"
            "float outdoors=camera.w==0.?fog.w:0.;"
            "float above_fog=sky_share(elev,outdoors);"
            "float visible=above_fog*(1.-smoothstep(fog.x,fog.y,exitDepth));"
            "if(camera.w<0.) visible*=1.+camera.w;"
            "vec3 rgb=haze;"
            "if(camera.w>0.?above_fog>0.:visible>0.){\n"
            "#ifndef PSX_NO_DYNAMIC_SKY\n"
            "if(u_cloud_motion.y>0.) rgb=cloud_atmosphere(cloud_world_from_view(ray)); else\n"
            "#endif\n"
            "rgb=texture(sky,vec2(u,clamp(1.-sqrt(max(0.,sin(elev))),0.,1.))).rgb*0.87;}"
            "if(camera.w>0.) {float reach=1.-smoothstep(fog.x,fog.y,source_depth_scale/gl_FragCoord.w);"
            "frag=vec4(mix(haze,rgb,above_fog),fog.w*reach);return;}"
            "frag=vec4(mix(haze,rgb,visible),0.); }");
    if (!panorama && !night->geometry) night->geometry = build_program(
            "#version 330 core\nlayout(location=0) in vec3 world; layout(location=1) in vec2 uv; layout(location=2) in vec2 material;"
            "layout(location=3) in vec2 translucent_uv; uniform int supplied_mesh;"
            "uniform vec4 camera, project, view_lens; out vec2 texel; out vec3 ray; flat out ivec2 tile;"
            PSX_CAMERA_SPACE_GLSL
            "void main(){vec3 p=world-camera.xyz;if(material.y==65535. && dot(-p.xz,uv)>0.){gl_Position=vec4(2.,2.,2.,1.);return;}"
            "vec2 forward=vec2(cos(camera.w),sin(camera.w));"
            "float z=dot(p.xz,forward);float x=dot(p.xz,vec2(forward.y,-forward.x));tile=ivec2(material);ray=p;"
            "texel=tile.y==65535?(supplied_mesh!=0?translucent_uv:vec2(tile.x&1,tile.x>>1)):uv;"
            "vec3 turned=camera_space(vec3(x,-p.y,z),view_lens);"
            "gl_Position=vec4(turned.x*project.x,turned.z*project.y+turned.y*project.z,turned.z-1.,turned.z);}",
            "#version 330 core\nuniform vec4 project; uniform usampler2D vram; in vec2 texel; in vec3 ray; flat in ivec2 tile; out vec4 frag;"
            TRITON_SKY_SHARE
            "int word(int x,int y){return int(texelFetch(vram,ivec2(x&1023,y&511),0).r);}"
            "void main(){vec3 haze=" TRITON_FOG_COLOR ";"
            "if(tile.y==65535){"
            "float open=project.w>0.?project.w*sky_share(atan(ray.y/max(length(ray.xz),0.01)),project.w):0.;"
            "float clear=max(smoothstep(0.5,1.,texel.y),open);"
            "frag=vec4(haze,(1.-clear)*smoothstep(0.,0.08,min(texel.x,1.-texel.x)));return;}"
            "ivec2 uv=ivec2(floor(texel))&255;int page=tile.y, depth=(page>>7)&3;"
            "int shift=depth==0?2:depth==1?1:0;"
            "int pixel=word((page&15)*64+(uv.x>>shift),((page>>4)&1)*256+uv.y);"
            "if(shift!=0){int bits=16>>shift;int index=(pixel>>((uv.x&((1<<shift)-1))*bits))&((1<<bits)-1);"
            "pixel=word((tile.x&63)*16+index,tile.x>>6);} if(pixel==0)discard;frag=vec4(haze,0.);}");
}

static int night_prepare(NightRenderer *night, NightSky sky) {
    const int native = night == &s_night_game || night == &s_chemical_game || night == &s_rooftops_game;
    SharedSkyTexture *texture = &s_night_shared[sky];
    if (night->loaded) {
        if (native && night->embedded && night->ready) sky_texture_publish(texture, night->texture);
        return night->ready;
    }
    night->loaded = 1;
    SDL_Surface *rgb = night_preview_pixels(sky);
    night->embedded = rgb == NULL;
    const GLuint shared = night->embedded && !native ? sky_texture_acquire(texture) : 0;
    if (night->embedded && !shared) rgb = night_embedded_pixels(sky);
    if (!shared && !rgb) return 0;
    const int panorama = sky != NIGHT_TERRAIN;
    const int expected = shared || sky == SKY_ROOFTOPS ||
        (sky == SKY_CHEMICAL ? rgb->w == 2048 && rgb->h == 1536 :
                             (rgb->w == 4608 && rgb->h == 640) || (rgb->w == 1280 && rgb->h == 384));
    if (expected && (shared || rgb->pitch == rgb->w * 3)) {
        night_prepare_programs(night, panorama);
        if (night->program && (panorama || night->geometry)) {
            if (!panorama) {
                night->surface = p_glGetUniformLocation(night->program, "surface");
                night->sky_eye = p_glGetUniformLocation(night->program, "eye");
                night->sky_projection = p_glGetUniformLocation(night->program, "projection");
                night->supplied_window = p_glGetUniformLocation(night->program, "supplied_mesh");
                night->transform = p_glGetUniformLocation(night->geometry, "camera");
                night->projection = p_glGetUniformLocation(night->geometry, "project");
                night->geometry_lens = p_glGetUniformLocation(night->geometry, "view_lens");
                night->supplied_terrain = p_glGetUniformLocation(night->geometry, "supplied_mesh");
                p_glGenVertexArrays(1, &night->mesh_vao);
                p_glGenBuffers(1, &night->buffer);
            }
            night->frame = p_glGetUniformLocation(night->program, "frame");
            night->heading = p_glGetUniformLocation(night->program, "camera");
            night->focal_y = p_glGetUniformLocation(night->program, "focal_y");
            night->lens = p_glGetUniformLocation(night->program, "view_lens");
            night->lens_focal = p_glGetUniformLocation(night->program, "view_focal");
            night->fog = p_glGetUniformLocation(night->program, "fog");
            night->clouds = cloud_uniform_locations(night->program);
            if (!night->vao) p_glGenVertexArrays(1, &night->vao);
            if (shared) {
                glBindTexture(GL_TEXTURE_2D, shared);
                night->texture = shared;
                night->ready = 1;
                return 1;
            }
            glGenTextures(1, &night->texture);
            glBindTexture(GL_TEXTURE_2D, night->texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            GLint limit = 0, uploaded = 0;
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
            int width = rgb->w, height = rgb->h;
            unsigned char *pixels = (unsigned char *)rgb->pixels;
            while (limit > 0 && (width > limit || height > limit) && width >= 2 && height >= 2) {
                const int half_width = width / 2, half_height = height / 2;
                for (int y = 0; y < half_height; ++y) {
                    for (int x = 0; x < half_width; ++x) {
                        const int src = 3 * (2 * y * width + 2 * x), dst = 3 * (y * half_width + x);
                        for (int c = 0; c < 3; ++c)
                            pixels[dst+c] = (unsigned char)((pixels[src+c] + pixels[src+3+c] +
                                pixels[src+3*width+c] + pixels[src+3*width+3+c] + 2) / 4);
                    }
                }
                width = half_width; height = half_height;
            }
            if (night->texture && width <= limit && height <= limit) {
                GLint alignment, row_length, unpack;
                glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
                glGetIntegerv(PSXGL_UNPACK_ROW_LENGTH, &row_length);
                glGetIntegerv(0x88EF, &unpack);
                p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glPixelStorei(PSXGL_UNPACK_ROW_LENGTH, 0);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, pixels);
                glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &uploaded);
                glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
                glPixelStorei(PSXGL_UNPACK_ROW_LENGTH, row_length);
                p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
                night->ready = uploaded == width;
                if (night->embedded && native && night->ready) sky_texture_publish(texture, night->texture);
            }
        }
    }
    if (rgb) night_free_pixels(rgb);
    return night->ready;
}

static void night_draw_blended(int first, int count) {
    enum { equation_rgb = 0x8009, equation_alpha = 0x883D, src_rgb = 0x80C9,
           dst_rgb = 0x80C8, src_alpha = 0x80CB, dst_alpha = 0x80CA };
    GLint eq_rgb, eq_alpha, src, dst, src_a, dst_a;
    glGetIntegerv(equation_rgb, &eq_rgb); glGetIntegerv(equation_alpha, &eq_alpha);
    glGetIntegerv(src_rgb, &src); glGetIntegerv(dst_rgb, &dst);
    glGetIntegerv(src_alpha, &src_a); glGetIntegerv(dst_alpha, &dst_a);
    glEnable(GL_BLEND);
    p_glBlendEquationSeparate(PSXGL_FUNC_ADD, PSXGL_FUNC_ADD);
    p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, first, count);
    p_glBlendFuncSeparate(src, dst, src_a, dst_a);
    p_glBlendEquationSeparate(eq_rgb, eq_alpha);
    glDisable(GL_BLEND);
}

static int night_draw(NightRenderer *night, NightView current, NightView prior, float alpha, int width, int y, int scale,
                       float focal_x, float focal_y, GLuint vram, int clip_first, int clip_end, NightDrawState state) {
    night->outdoor_exposure = 0;
    CloudField *cloud_field = night == &s_night_game ? &s_cloud_game : &s_cloud_between;
    const int view = current.view;
    if (view < 0) return 0;
    prior = *cloud_prior_view(&current,&prior);
    const NightSky sky = current.camera[3] == PSX_ROOFTOPS_SKY ? SKY_ROOFTOPS :
                         current.camera[3] < 0 ? SKY_CHEMICAL : NIGHT_TERRAIN;
    if (sky == SKY_CHEMICAL) night = night == &s_night_game ? &s_chemical_game : &s_chemical_between;
    if (sky == SKY_ROOFTOPS) night = night == &s_night_game ? &s_rooftops_game : &s_rooftops_between;
    const int wants_sky = psx_game_enhanced_skyboxes() && (!night->loaded || night->ready);
    const int wants_smoke = sky == SKY_CHEMICAL && current.smoke_tick >= 0 &&
                            (!night->smoke_loaded || (night->geometry && night->vao)) &&
                            (view_lens(current.camera_mode,(float)width,current.horizon,focal_x,focal_y).compression==0.0 ||
                             night_smoke_visible(&prior,&current,width,240,focal_x,focal_y));
    if (!wants_sky && !wants_smoke) return 0;
    const int preserve = state == NIGHT_PRESERVE_STATE;
    GLint texture = 0, active_unit = PSXGL_TEXTURE0;
    if (preserve) glGetIntegerv(0x84E0, &active_unit);
    p_glActiveTexture(PSXGL_TEXTURE0);
    if (preserve) glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    const int draw_sky = wants_sky && night_prepare(night, sky);
    const int draw_smoke = wants_smoke && night_prepare_smoke(night);
    if (draw_sky || draw_smoke) {
        GLint program = 0, vao = 0;
        if (preserve) {
            glGetIntegerv(0x8B8D, &program);
            glGetIntegerv(0x85B5, &vao);
        }
        const GLboolean depth = !preserve || glIsEnabled(GL_DEPTH_TEST);
        const GLboolean stencil = preserve && glIsEnabled(GL_STENCIL_TEST);
        const GLboolean blend = preserve && glIsEnabled(GL_BLEND), cull = preserve && glIsEnabled(GL_CULL_FACE);
        const GLboolean depth_clamp = sky == NIGHT_TERRAIN && (!preserve || glIsEnabled(PSXGL_DEPTH_CLAMP));
        if (state == NIGHT_TEMPORAL_DEPTH) {
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_EQUAL);
            glDepthMask(GL_FALSE);
            glDepthRange(1.0, 1.0);
        } else glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
        // Unlike the guest faces, the fog mesh needs its near clip plane before perspective division.
        if (depth_clamp) glDisable(PSXGL_DEPTH_CLAMP);
        p_glBindVertexArray(night->vao);
        if (draw_sky) {
            p_glUseProgram(night->program);
            glBindTexture(GL_TEXTURE_2D, night->texture);
        }
        if (draw_sky && sky == NIGHT_TERRAIN) {
            NightTerrainCache *mesh = &night->terrain;
            const int wants_source = mesh->source_count != mesh->count &&
                psx_camera_compression(current.camera_mode, width * 0.5, focal_x) > 0.0;
            if (night_terrain_needs_refresh(mesh, current.camera[3], wants_source))
                night_terrain_refresh(mesh, current.camera[3], psx_host_mono_ms(),
                                      psx_game_night_geometry, night_upload_terrain, night, realloc);
        }
        const int previous = prior.view;
        float turn = (float)((view & 255) - (previous & 255)) + current.yaw_fraction - prior.yaw_fraction;
        if (turn >= 128.0f) turn -= 256.0f;
        if (turn < -128.0f) turn += 256.0f;
        const float horizon = prior.horizon + alpha * (current.horizon - prior.horizon);
        const float prev_open = (previous >> 24) / 127.0f, now_open = (view >> 24) / 127.0f;
        const float outside = (1.0f-alpha) * (prior.balcony ? 0.0f : prev_open) +
                              alpha * (current.balcony ? 0.0f : now_open);
        const float windows = (1.0f-alpha) * (prior.balcony ? prev_open : 0.0f) +
                              alpha * (current.balcony ? now_open : 0.0f);
        const int old_basin = (previous >> 16) & 255, new_basin = (view >> 16) & 255;
        const float basin = (old_basin + alpha * (new_basin - old_basin)) / 255.0f;
        const float heading = (float)(previous & 255) + prior.yaw_fraction + alpha * turn;
        const PsxCameraProjection lens = view_lens(current.camera_mode,(float)width,horizon,focal_x,focal_y);
        const int projected = view_lens_active(lens);
        if (draw_sky) {
            p_glUniform4f(night->frame, width * 0.5f, (float)y, horizon, (float)scale);
            p_glUniform4f(night->lens,(float)lens.sine,(float)lens.cosine,(float)lens.compression,
                          current.camera_mode != PSX_CAMERA_LEGACY ? 1.0f : 0.0f);
            p_glUniform4f(night->lens_focal,(float)lens.focal_x,(float)lens.focal_y,0.0f,0.0f);
            p_glUniform1f(night->focal_y, focal_y);
            const int clouds = (sky == SKY_CHEMICAL && current.atmosphere == 2 && current.camera[3] == -1) ||
                               (sky == SKY_ROOFTOPS && current.atmosphere == 3) ||
                               (sky == NIGHT_TERRAIN && current.atmosphere == 5);
            cloud_uniforms(&night->clouds,cloud_field,&current,&prior,alpha,width,y,scale,focal_x,focal_y,clouds);
            const float layer = sky == SKY_CHEMICAL ? (float)(-current.camera[3] - 1) : sky == SKY_ROOFTOPS ? 0.0f : -windows;
            const float fog_lift = sky == SKY_ROOFTOPS ? 0.25f : 0.0f;
            p_glUniform4f(night->heading, -heading / 256.0f, focal_x, fog_lift, layer);
        }
        float eye[3];
        for (int i=0; i<3; ++i) eye[i]=(float)prior.camera[i]+alpha*((float)current.camera[i]-(float)prior.camera[i]);
        float start = prior.fog_start + alpha * (current.fog_start - prior.fog_start);
        float end = prior.fog_end + alpha * (current.fog_end - prior.fog_end);
        float yaw = heading * (6.28318530718f / 256.0f);
        if (draw_sky && sky != NIGHT_TERRAIN) {
            if (sky == SKY_CHEMICAL)
                p_glUniform4f(night->fog, 22.0f / 31.0f, 19.0f / 31.0f, 6.0f / 31.0f, 3.0f);
            else p_glUniform4f(night->fog, 15.0f / 31.0f, 15.0f / 31.0f, 18.0f / 31.0f, 1.0f);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        if (draw_smoke) {
            const int elapsed = night_smoke_elapsed(&prior, &current);
            const uint32_t tick = (uint32_t)(elapsed >= 0 ? prior.smoke_tick : current.smoke_tick);
            const float phase = (float)(tick % PSX_FACTORY_SMOKE_CYCLE) + (elapsed >= 0 ? alpha * elapsed : 0.0f);
            float smoke_horizon = horizon;
            if (elapsed < 0) {
                for (int axis = 0; axis < 3; ++axis) eye[axis] = (float)current.camera[axis];
                yaw = ((view & 255) + current.yaw_fraction) * (6.28318530718f / 256.0f);
                smoke_horizon = current.horizon;
                start = current.fog_start;
                end = current.fog_end;
            }
            p_glUseProgram(night->geometry);
            p_glUniform4f(night->transform, eye[0], eye[1], eye[2], yaw);
            const PsxCameraProjection smoke_lens = view_lens(current.camera_mode,(float)width,smoke_horizon,focal_x,focal_y);
            const int smoke_projected = view_lens_active(smoke_lens);
            p_glUniform4f(night->geometry_lens,(float)smoke_lens.sine,(float)smoke_lens.cosine,(float)smoke_lens.compression,(float)smoke_projected);
            p_glUniform4f(night->projection, 2.0f * (float)smoke_lens.focal_x / width,
                          2.0f * (y + (smoke_projected ? 120.0f : smoke_horizon)) / VRAM_H - 1.0f,
                          2.0f * (float)smoke_lens.focal_y / VRAM_H, 0.0f);
            p_glUniform4f(night->smoke, phase / PSX_FACTORY_SMOKE_CYCLE, start, end, 0.0f);
            if(smoke_lens.compression>0.0){
                const int count=factory_smoke_mesh(&night->aux,eye,yaw,phase/PSX_FACTORY_SMOKE_CYCLE,smoke_lens,width/(2.0*focal_x),120.0/focal_y);
                if(night_aux_bind(night,count,6,1)){p_glUniform1i(night->supplied_smoke,1);night_draw_blended(0,count);}
                p_glUniform1i(night->supplied_smoke,0);
            }else night_draw_blended(0, 3 * FACTORY_SMOKE_SECTIONS * 6);
        } else if (draw_sky && sky == NIGHT_TERRAIN && night->terrain.count > 0) {
            const float ceiling=fmaxf(night->terrain.ceiling-eye[1],1.0f);
            const int reaches_sky=projected?psx_camera_fog_exit_visible(atan((horizon-120.0)/focal_y),focal_y,horizon,end,ceiling)
                                            :horizon*end>ceiling*focal_y;
            const int has_windows = windows > 0.0f;
            const int needs_terrain = has_windows || outside > 0.0f || reaches_sky;
            const double half_x = width / (2.0 * focal_x);
            const int fog_cull = windows >= 0.0f &&
                                 night_terrain_fog_covers_horizon(lens, half_x, ceiling, start, end, 0) &&
                                 night->terrain.fog_coordinates_safe && night_terrain_position_safe(eye);
            NightTerrainFrame frame;
            // Keep the guest clear and its original fog if any required part of the replacement fails to prepare.
            if (night_prepare_terrain_frame(night, eye, yaw, lens, half_x, 120.0 / focal_y, fog_cull,
                                             has_windows, needs_terrain, vram, &frame)) {
                night->outdoor_exposure = fmaxf(outside, basin);
                if (lens.compression > 0.0) p_glBindVertexArray(night->vao);
                p_glUniform4f(night->fog, start, end, night->terrain.ceiling - eye[1], outside);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                if (frame.window_count > 0) {
                    p_glUniform4f(night->sky_eye, eye[0], eye[1], eye[2], yaw);
                    p_glUniform4f(night->sky_projection, 2.0f * (float)lens.focal_x / width,
                                  2.0f * (y + (projected ? 120.0f : horizon)) / VRAM_H - 1.0f,
                                  2.0f * (float)lens.focal_y / VRAM_H, 0.0f);
                    p_glUniform1i(night->surface, 1);
                    p_glUniform4f(night->heading, -heading / 256.0f, focal_x, 0.0f, 1.0f);
                    p_glUniform4f(night->fog, start, end, night->terrain.ceiling - eye[1], windows);
                    if (lens.compression > 0.0) {
                        p_glBindVertexArray(night->aux_window_vao);
                        p_glUniform1i(night->supplied_window, 1);
                    }
                    night_draw_blended(0, frame.window_count);
                    p_glUniform1i(night->supplied_window, 0);
                    p_glUniform1i(night->surface, 0);
                }
                if (frame.terrain_count > 0) {
                    p_glUseProgram(night->geometry);
                    p_glBindVertexArray(lens.compression > 0.0 ? night->aux_vao : night->mesh_vao);
                    glBindTexture(GL_TEXTURE_2D, vram);
                    p_glUniform4f(night->transform, eye[0], eye[1], eye[2], yaw);
                    p_glUniform4f(night->geometry_lens,(float)lens.sine,(float)lens.cosine,(float)lens.compression,(float)projected);
                    p_glUniform4f(night->projection, 2.0f * (float)lens.focal_x / width,
                                  2.0f * (y + (projected ? 120.0f : horizon)) / VRAM_H - 1.0f,
                                  2.0f * (float)lens.focal_y / VRAM_H, night->outdoor_exposure);
                    p_glUniform1i(night->supplied_terrain, lens.compression > 0.0);
                    if (frame.solid_count > 0) {
                        const int row = projected && clip_end > clip_first && windows >= 0.0f &&
                            night->terrain.fog_coordinates_safe &&
                            focal_y >= 64.0f && focal_y <= 512.0f && lens.focal_x > 0.0 ?
                            night_terrain_fog_row(lens, width / (2.0 * lens.focal_x), ceiling, start, end, frame.window_count) : -1;
                        const int limit = row >= 0 ? (y + row) * scale : clip_end;
                        if (limit < clip_end)
                            glScissor(0, clip_first, width * scale, limit > clip_first ? limit - clip_first : 0);
                        glDrawArrays(GL_TRIANGLES, 0, frame.solid_count);
                        if (limit < clip_end) glScissor(0, clip_first, width * scale, clip_end - clip_first);
                    }
                    if (frame.solid_count < frame.terrain_count)
                        night_draw_blended(frame.solid_count, frame.terrain_count - frame.solid_count);
                    p_glUniform1i(night->supplied_terrain, 0);
                }
            }
        }
        p_glBindVertexArray((GLuint)vao); p_glUseProgram((GLuint)program);
        if (state == NIGHT_TEMPORAL_DEPTH) {
            glDepthRange(0.0, 1.0);
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_ALWAYS);
        }
        if (depth) glEnable(GL_DEPTH_TEST);
        if (stencil) glEnable(GL_STENCIL_TEST);
        if (blend) glEnable(GL_BLEND);
        if (cull) glEnable(GL_CULL_FACE);
        if (depth_clamp) glEnable(PSXGL_DEPTH_CLAMP);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    p_glActiveTexture((GLenum)active_unit);
    return draw_sky && sky == SKY_CHEMICAL && night->clouds.enabled;
}

#undef TRITON_FOG_COLOR
#undef TRITON_SKY_SHARE
