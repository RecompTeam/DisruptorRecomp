/* Only the presentation mesh is split. Canonical GP0 draws and the interpolation matcher's source vertices stay unchanged. */
#include "gpu_view_clip.h"
#include "gpu_world_texel.h"
#include <limits.h>

typedef struct { float *vertices; size_t capacity; int warned, borrowed; } CameraBatchBuffer;
static CameraBatchBuffer s_camera_game_batch, s_camera_between_batch;

typedef struct {
    CameraBatchBuffer storage;
    uint32_t *indices;
    size_t index_capacity, index_count, vertex_count, index_offset, index_size;
} CameraIndexBuffer;

typedef struct CameraIndexDraw {
    const CameraIndexBuffer *buffer;
    size_t first_index, reverse_index;
    int count;
    size_t grown_index;
    int grown_count;
    size_t depth_index;
    int solid_count;
} CameraIndexDraw;

static CameraIndexBuffer s_camera_game_indices, s_camera_between_indices;

typedef struct {
    PsxCameraProjection lens;
    double cx, cy, fx, fy, yaw_sine, yaw_cosine, half_x, half_y;
    int full_yaw, temporal;
    const uint64_t *native_ids;
} CameraBatchView;

static CameraBatchView camera_batch_view(int mode, float width, float cx, float top, float horizon, float fx, float fy,
                                          float yaw_sine, float yaw_cosine, int full_yaw, int temporal) {
    if(fabsf(yaw_sine)<=0.0000001f){yaw_sine=0.0f;yaw_cosine=1.0f;}
    return (CameraBatchView){view_lens(mode,width,horizon,fx,fy),cx,top+horizon,fx,fy,yaw_sine,yaw_cosine,
                             width/(2.0*fx),120.0/fy,full_yaw,temporal,NULL};
}

static void camera_batch_release(CameraBatchBuffer *buffer) {
    if (!buffer->borrowed) free(buffer->vertices);
    memset(buffer,0,sizeof *buffer);
}

static int camera_batch_room(CameraBatchBuffer *buffer, size_t values) {
    if(values<=buffer->capacity)return 1;
    if (buffer->borrowed) { buffer->warned=1; return 0; }
    size_t room=buffer->capacity?buffer->capacity:4096u;
    while(room<values) {
        if(room>SIZE_MAX/2u/sizeof(float))return 0;
        room*=2u;
    }
    float *next=(float *)realloc(buffer->vertices,room*sizeof(float));
    if(!next){
        if(!buffer->warned){fprintf(stderr,"psxrecomp: camera split buffer allocation failed\n");buffer->warned=1;}
        return 0;
    }
    buffer->vertices=next; buffer->capacity=room; return 1;
}

static int camera_batch_points(const float *triangle,int stride,int position,int near_face,const CameraBatchView *view,
                               PsxCameraRay points[3],PsxCameraRay turned[3]) {
    if(view->yaw_sine==0.0 && view->yaw_cosine==1.0) {
        for(int i=0;i<3;++i) {
            const float *vertex=triangle+i*stride;
            const double w=near_face?vertex[22]:1.0;
            points[i]=(PsxCameraRay){(vertex[position]-view->cx)/view->fx*w,
                                     (vertex[position+1]-view->cy)/view->fy*w,w};
            turned[i]=psx_camera_turn(view->lens,points[i]);
            if(!isfinite(turned[i].x+turned[i].y+turned[i].z))return 0;
        }
        return 1;
    }
    for(int i=0;i<3;++i) {
        const float *vertex=triangle+i*stride;
        const double x=(vertex[position]-view->cx)/view->fx, y=(vertex[position+1]-view->cy)/view->fy;
        double den=view->yaw_cosine-x*view->yaw_sine;
        if(near_face && fabs(den)<0.01)den=den<0.0?-0.01:0.01;
        if(!near_face && fabs(den)<=0.01)return 0;
        const double px=(x*view->yaw_cosine+view->yaw_sine)/den;
        const double py=view->full_yaw?y/den:y;
        const double w=near_face?vertex[22]*den:1.0;
        points[i]=(PsxCameraRay){px*w,py*w,w};
        turned[i]=psx_camera_turn(view->lens,points[i]);
        if(!isfinite(turned[i].x+turned[i].y+turned[i].z))return 0;
    }
    return 1;
}

static double camera_batch_value(const float *triangle,int stride,int index,PsxViewCorner corner) {
    const double values[3]={triangle[index],triangle[stride+index],triangle[2*stride+index]};
    return psx_view_mix(corner,values);
}

typedef struct {
    double x[3],y[3],z[3],reciprocal[3];
    int flow,perspective,reciprocal_depth;
} CameraBatchFace;

static CameraBatchFace camera_batch_face(const float *triangle,int stride,int textured,int near_face,
                                         const CameraBatchView *view,const PsxCameraRay points[3]) {
    CameraBatchFace face={0};
    for(int i=0;i<3;++i){face.x[i]=points[i].x;face.y[i]=points[i].y;face.z[i]=points[i].z;}
    if(textured) {
        face.flow=psx_world_flow_material_vertex(triangle);
        face.perspective=!near_face && triangle[22]>0.0f && triangle[stride+22]>0.0f && triangle[2*stride+22]>0.0f;
    }
    if(!view->temporal && !near_face) {
        const int depth=textured?23:9;
        const double own[3]={triangle[depth],triangle[stride+depth],triangle[2*stride+depth]};
        if(fabs(own[0])>16.0 && fabs(own[1])>16.0 && fabs(own[2])>16.0 && own[0]*own[1]>0.0 && own[0]*own[2]>0.0) {
            for(int i=0;i<3;++i)face.reciprocal[i]=1.0/own[i];
            face.reciprocal_depth=1;
        }
    }
    return face;
}

static void camera_batch_vertex(float *out,const float *triangle,int stride,int textured,int near_face,
                                 const CameraBatchView *view,const CameraBatchFace *face,PsxViewCorner corner) {
    memcpy(out,triangle,(size_t)stride*sizeof(float));
    const int pos=textured?20:7, depth=textured?23:9;
    const double x=psx_view_mix(corner,face->x),y=psx_view_mix(corner,face->y),z=psx_view_mix(corner,face->z);
    const double old_z=x*view->yaw_sine+z*view->yaw_cosine;
    const double old_x=x*view->yaw_cosine-z*view->yaw_sine;
    const double safe_z=fabs(old_z)>1e-8?old_z:copysign(1e-8,old_z);
    const double safe_post_z=fabs(z)>1e-8?z:copysign(1e-8,z);
    out[pos]=(float)(view->cx+view->fx*old_x/safe_z);
    out[pos+1]=(float)(view->cy+view->fy*y/(view->full_yaw?safe_z:safe_post_z));
    // The fan retains original corners. Their varying data needs no barycentric interpolation.
    if (textured && !near_face && !face->flow) {
        for (int i=0; i<3; ++i) {
            if (corner.weights[i]!=1.0 || corner.weights[(i+1)%3]!=0.0 || corner.weights[(i+2)%3]!=0.0) continue;
            const float *source=triangle+i*stride;
            memcpy(out,source,8*sizeof(float));
            out[22]=face->perspective?source[22]:0.0f;
            out[depth]=source[depth];
            return;
        }
    }
    out[0]=(float)camera_batch_value(triangle,stride,0,corner);
    out[1]=(float)camera_batch_value(triangle,stride,1,corner);
    const int colour=textured?4:2;
    for(int i=colour;i<colour+4;++i)out[i]=(float)camera_batch_value(triangle,stride,i,corner);
    if(textured) {
        double q=0.0, uv[2]={0.0,0.0};
        double lava[2]={0.0,0.0};
        const int flow=face->flow,perspective=face->perspective;
        for(int i=0;i<3;++i) {
            const double weight=corner.weights[i]*(perspective?triangle[i*stride+22]:1.0);
            q+=weight;uv[0]+=weight*triangle[i*stride+2];uv[1]+=weight*triangle[i*stride+3];
            if(flow){lava[0]+=weight*triangle[i*stride+7];lava[1]+=weight*triangle[i*stride+27];}
        }
        out[2]=(float)(uv[0]/q);out[3]=(float)(uv[1]/q);
        if(flow){out[7]=(float)(lava[0]/q);out[27]=(float)(lava[1]/q);}
        out[22]=(float)(near_face?old_z:perspective?q:0.0);
    }
    if(face->reciprocal_depth) {
        out[depth]=(float)(1.0/psx_view_mix(corner,face->reciprocal));
        return;
    }
    out[depth]=(float)camera_batch_value(triangle,stride,depth,corner);
}

static int camera_batch_split_triangle(const float *triangle,int first,int stride,int textured,int flags,int position,
                                       const CameraBatchView *view,PsxCameraRay points[3],int *near_face,
                                       PsxViewCorner pieces[PSX_VIEW_PIECES_MAX],int reuse[PSX_VIEW_PIECES_MAX]) {
    /* Only the presentation copy collapses. Native depth is not a cut marker, and TEX_VS can move sky columns. */
    if (textured && stride >= 28 && triangle[19] == 3.0f) {
        const float *second = triangle + stride, *third = second + stride;
        const int cut = view->temporal
            ? triangle[23] == 0.999999f && second[23] == triangle[23] && third[23] == triangle[23]
            : view->native_ids && view->native_ids[first] == TEMPORAL_CUT_IDENTITY &&
              view->native_ids[first+1] == TEMPORAL_CUT_IDENTITY && view->native_ids[first+2] == TEMPORAL_CUT_IDENTITY;
        if (cut && second[19] == 3.0f && third[19] == 3.0f &&
            second[20] == triangle[20] && third[20] == triangle[20] && second[21] == triangle[21] && third[21] == triangle[21] &&
            triangle[27] == 0.0f && second[27] == 0.0f && third[27] == 0.0f &&
            isfinite(triangle[20]) && isfinite(triangle[21]))
            return 0;
    }
    *near_face=textured && triangle[flags]>3.5f && triangle[flags]<4.5f;
    PsxCameraRay turned[3];
    if(triangle[flags]>0.5f && camera_batch_points(triangle,stride,position,*near_face,view,points,turned))
        return psx_view_split_triangle_reuse(turned,view->half_x,view->half_y,pieces,reuse);
    return -1;
}

static const float *camera_split_batch(CameraBatchBuffer *buffer,const float *source,int *count,int textured,int stride,
                                       const CameraBatchView *view) {
    if(view->lens.compression==0.0 || *count<=0 || *count%3!=0)return source;
    const int flags=textured?19:6,position=textured?20:7;
    int copied=0, changed=0;
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    int reuse[PSX_VIEW_PIECES_MAX];
    for(int first=0;first<*count;first+=3) {
        const float *triangle=source+(size_t)first*stride;
        int near_face;
        PsxCameraRay points[3];
        const int produced=camera_batch_split_triangle(triangle,first,stride,textured,flags,position,view,points,&near_face,pieces,reuse);
        if(!changed && produced<0)continue;
        if(!changed) {
            if(!camera_batch_room(buffer,(size_t)*count*stride))return source;
            memcpy(buffer->vertices,source,(size_t)first*stride*sizeof(float));copied=first;changed=1;
        }
        if(!camera_batch_room(buffer,(size_t)(copied+(produced<0?3:produced))*stride))return source;
        if(produced<0) {
            memcpy(buffer->vertices+(size_t)copied*stride,triangle,(size_t)3*stride*sizeof(float));copied+=3;
        } else if(produced>0) {
            const int base=copied;
            const CameraBatchFace face=camera_batch_face(triangle,stride,textured,near_face,view,points);
            for(int i=0;i<produced;++i) {
                float *out=buffer->vertices+(size_t)copied*stride;
                if(reuse[i]>=0) {
                    memcpy(out,buffer->vertices+(size_t)(base+reuse[i])*stride,(size_t)stride*sizeof(float));
                } else {
                    camera_batch_vertex(out,triangle,stride,textured,near_face,view,&face,pieces[i]);
                }
                ++copied;
            }
        }
    }
    if(!changed)return source;
    *count=copied;return buffer->vertices;
}

/* The index fan is emitted once, in the same triangle/corner order as the expanded mesh. */
static void camera_index_reset(CameraIndexBuffer *buffer) {
    buffer->index_count=buffer->vertex_count=buffer->index_offset=buffer->index_size=0;
}

static void camera_index_release(CameraIndexBuffer *buffer) {
    camera_batch_release(&buffer->storage);
    free(buffer->indices);
    memset(buffer,0,sizeof *buffer);
}

#define CAMERA_INDEX_WORD_LIMIT (32u*1024u*1024u/sizeof(float))
static int camera_index_room(CameraIndexBuffer *buffer,size_t extra_vertices,size_t extra_indices,int stride) {
    if(stride<=0 || extra_vertices>UINT32_MAX-buffer->vertex_count ||
       extra_indices>SIZE_MAX-buffer->index_count)return 0;
    const size_t vertices=buffer->vertex_count+extra_vertices,indices=buffer->index_count+extra_indices;
    if(vertices>CAMERA_INDEX_WORD_LIMIT/(size_t)stride ||
       indices>CAMERA_INDEX_WORD_LIMIT-vertices*(size_t)stride ||
       !camera_batch_room(&buffer->storage,vertices*(size_t)stride))return 0;
    if(indices<=buffer->index_capacity)return 1;
    size_t room=buffer->index_capacity?buffer->index_capacity:4096u;
    while(room<indices){
        if(room>SIZE_MAX/2u/sizeof(uint32_t))return 0;
        room*=2u;
    }
    uint32_t *next=(uint32_t *)realloc(buffer->indices,room*sizeof(uint32_t));
    if(!next)return 0;
    buffer->indices=next;buffer->index_capacity=room;return 1;
}

static const float *camera_draw_vertex(const CameraIndexDraw *draw,const float *vertices,int corner,int stride) {
    return draw ? draw->buffer->storage.vertices+(size_t)draw->buffer->indices[draw->first_index+(size_t)corner]*stride
                : vertices+(size_t)corner*stride;
}

/* Uncut runs retain their original corner order even between two clipped faces. */
static int camera_index_copy_run(CameraIndexBuffer *buffer,const float *vertices,int count,int stride) {
    if(!count)return 1;
    if(!camera_index_room(buffer,(size_t)count,(size_t)count,stride))return 0;
    memcpy(buffer->storage.vertices+buffer->vertex_count*(size_t)stride,vertices,(size_t)count*stride*sizeof(float));
    uint32_t *indices=buffer->indices+buffer->index_count;
    for(int i=0;i<count;++i)indices[i]=(uint32_t)buffer->vertex_count+(uint32_t)i;
    buffer->index_count+=(size_t)count;
    buffer->vertex_count+=(size_t)count;
    return 1;
}

/* 0: unchanged, 1: split (possibly fully clipped), -1: allocation failure, with the earlier spans intact. */
static int camera_index_append(CameraIndexBuffer *buffer,const float *source,int count,int textured,int stride,
                               const CameraBatchView *view,int reverse_depth,int reverse_limit,CameraIndexDraw *draw) {
    *draw=(CameraIndexDraw){0};
    if(view->lens.compression==0.0 || count<=0 || count%3!=0)return 0;
    const size_t start_vertex=buffer->vertex_count,start_index=buffer->index_count;
    const int flags=textured?19:6,position=textured?20:7;
    int run=0;
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    int reuse[PSX_VIEW_PIECES_MAX];
    for(int first=0;first<count;first+=3){
        const float *triangle=source+(size_t)first*stride;
        PsxCameraRay points[3];
        int near_face;
        const int produced=camera_batch_split_triangle(triangle,first,stride,textured,flags,position,view,points,&near_face,pieces,reuse);
        if(produced<0)continue;
        if(!camera_index_copy_run(buffer,source+(size_t)run*stride,first-run,stride))goto fail;
        run=first+3;
        if(produced>0){
            if(!camera_index_room(buffer,(size_t)produced,(size_t)produced,stride))goto fail;
            const size_t base=buffer->index_count;
            const CameraBatchFace face=camera_batch_face(triangle,stride,textured,near_face,view,points);
            for(int corner=0;corner<produced;++corner){
                uint32_t index;
                if(reuse[corner]>=0)index=buffer->indices[base+(size_t)reuse[corner]];
                else{
                    index=(uint32_t)buffer->vertex_count++;
                    camera_batch_vertex(buffer->storage.vertices+(size_t)index*stride,triangle,stride,textured,near_face,view,&face,pieces[corner]);
                }
                buffer->indices[buffer->index_count++]=index;
            }
        }
    }
    if(!run)return 0;
    if(!camera_index_copy_run(buffer,source+(size_t)run*stride,count-run,stride))goto fail;
    const size_t logical=buffer->index_count-start_index;
    if(logical>INT_MAX)goto fail;
    *draw=(CameraIndexDraw){buffer,start_index,SIZE_MAX,(int)logical,0,0,0,0};
    if(reverse_depth && textured && logical>=6u && logical<=(size_t)reverse_limit){
        float front=0.0f,back=0.0f;
        for(int corner=0;corner<3;++corner){
            const float a=camera_draw_vertex(draw,NULL,corner,stride)[23];
            const float b=camera_draw_vertex(draw,NULL,(int)logical-3+corner,stride)[23];
            front+=reverse_depth==2?a:fabsf(a);back+=reverse_depth==2?b:fabsf(b);
        }
        if(front>back){
            if(!camera_index_room(buffer,0,logical,stride))goto fail;
            draw->reverse_index=buffer->index_count;
            for(size_t index=0;index<logical;index+=3)
                memcpy(buffer->indices+buffer->index_count+index,buffer->indices+start_index+logical-3-index,3*sizeof(uint32_t));
            buffer->index_count+=logical;
        }
    }
    return 1;
fail:
    buffer->vertex_count=start_vertex;buffer->index_count=start_index;*draw=(CameraIndexDraw){0};
    return -1;
}

/* Partition only a private depth list. The colour and fallback lists retain their exact ordering. */
static void camera_index_solid_depth(CameraIndexBuffer *buffer, CameraIndexDraw *draw, int stride, float mark) {
    draw->solid_count=0;
    if (draw->buffer!=buffer || stride<27 || draw->count<3 || draw->count%3 ||
        !camera_index_room(buffer,0,(size_t)draw->count,stride)) return;
    const size_t begin=draw->reverse_index!=SIZE_MAX ? draw->reverse_index : draw->first_index;
    const uint32_t *faces=buffer->indices+begin;
    uint32_t *partition=buffer->indices+buffer->index_count;
    int front=0,back=draw->count;
    for (int i=0;i<draw->count;i+=3) {
        int solid=1;
        for (int j=0;j<3;++j) {
            const float *vertex=buffer->storage.vertices+(size_t)faces[i+j]*stride;
            if (vertex[24]!=mark || vertex[26]!=0.0f) { solid=0;break; }
        }
        if (!solid) back-=3;
        memcpy(partition+(solid?front:back),faces+i,3*sizeof(*faces));
        if (solid) front+=3;
    }
    if (!front) return;
    draw->solid_count=front;
    draw->depth_index=front==draw->count ? begin : buffer->index_count;
    if (front!=draw->count) buffer->index_count+=(size_t)draw->count;
}

/* Both marked shaders clip all three ordinary corners during the grown-copy pass. Preserve mixed triangles. */
static void camera_index_grown(CameraIndexBuffer *buffer, CameraIndexDraw *draw, int stride) {
    if (draw->count < 96 || !camera_index_room(buffer, 0, (size_t)draw->count, stride)) return;
    draw->grown_index = buffer->index_count;
    const uint32_t *source = buffer->indices + draw->first_index;
    const float *flags = buffer->storage.vertices + 19;
    for (int first = 0; first < draw->count; first += 3) {
        const uint32_t *face = source + first;
        if (flags[(size_t)face[0]*stride] > 5.5f || flags[(size_t)face[1]*stride] > 5.5f ||
            flags[(size_t)face[2]*stride] > 5.5f) {
            memcpy(buffer->indices + buffer->index_count, face, 3*sizeof(*face));
            buffer->index_count += 3;
        }
    }
    draw->grown_count = (int)(buffer->index_count - draw->grown_index);
}

static const CameraIndexDraw *camera_grown_draw(const CameraIndexDraw *draw, CameraIndexDraw *range, int *count) {
    if (!draw || !draw->grown_index || draw->count != *count) return draw;
    *range = *draw;
    range->first_index = draw->grown_index;
    range->reverse_index = SIZE_MAX;
    range->solid_count = 0;
    *count = range->count = draw->grown_count;
    return range;
}

/* All ranges in a packed buffer share an absolute index space. Keep the restart sentinel unused. */
static size_t camera_index_pack(CameraIndexBuffer *buffer,int stride) {
    if(sizeof(float)!=sizeof(uint32_t))return 0;
    if(!buffer->index_count || stride<=0 || buffer->vertex_count>CAMERA_INDEX_WORD_LIMIT/(size_t)stride)return 0;
    const size_t values=buffer->vertex_count*(size_t)stride;
    if(buffer->index_count>CAMERA_INDEX_WORD_LIMIT-values ||
       !camera_batch_room(&buffer->storage,values+buffer->index_count))return 0;
    const size_t width=buffer->vertex_count<=UINT16_MAX ? sizeof(uint16_t) : sizeof(uint32_t);
    const size_t bytes=values*sizeof(float)+buffer->index_count*width;
    if(bytes>PTRDIFF_MAX)return 0;
    buffer->index_offset=values*sizeof(float);
    buffer->index_size=width;
    if(width==sizeof(uint16_t)){
        uint16_t *packed=(uint16_t *)(buffer->storage.vertices+values);
        for(size_t i=0;i<buffer->index_count;++i)packed[i]=(uint16_t)buffer->indices[i];
    }else memcpy(buffer->storage.vertices+values,buffer->indices,buffer->index_count*width);
    return bytes;
}

/* The normal pass overwrites every depth-writing texel of these ordinary world faces. */
static int camera_fill_depth_first(const float *vertices,int count,int stride,int projected,float dissolve_start,
                                   const CameraBatchView *view) {
    if(count<=0 || count%3 || stride<30 || !(dissolve_start>0.0f))return 0;
    const int dissolves=isfinite(dissolve_start);
    if(dissolves && (!view || (view->lens.sine==0.0 && view->lens.compression==0.0) ||
       !(view->fx>0.0 && view->fy>0.0) || !isfinite(view->fx+view->fy+view->cx+view->cy) ||
       !(fabs(view->yaw_sine)<=1.001 && fabs(view->yaw_cosine)<=1.001 &&
         fabs(view->lens.sine)<=1.001 && fabs(view->lens.cosine)<=1.001 &&
         view->lens.compression>=0.0 && view->lens.compression<=1.0)))return 0;
    const float limit=dissolves?dissolve_start-fmaxf(32.0f,dissolve_start/64.0f):INFINITY;
    int actual=0;
    for(int first=0;first<count;first+=3){
        const float *v=vertices+(size_t)first*stride;
        if(v[19]==7.0f && v[stride+19]==7.0f && v[2*stride+19]==7.0f)continue;
        const int near_face=v[19]==4.0f;
        const int no_order=projected && v[23]==v[stride+23] && v[23]==v[2*stride+23] &&
            ((v[23]>=0.99999f && v[23]<=1.0f) || (v[23]<=-0.99999f && v[23]>=-1.0f));
        for(int corner=0;corner<3;++corner){
            const float *q=v+corner*stride;
            if(q[19]!=(near_face?4.0f:3.0f) || (q[13]!=0.0f && q[13]!=1.0f) ||
               q[25]!=0.0f || q[26]!=0.0f || q[27]!=0.0f || q[28]!=0.0f || q[29]!=0.0f ||
               !isfinite(q[22]) || !isfinite(q[20]+q[21]) ||
               (corner && memcmp(v+8,q+8,12*sizeof(float))))return 0;
            // Close faces and equal far/near order sentinels have no fade varying.
            if(near_face || no_order)continue;
            if(!(q[22]>0.0f) || (projected && !(q[23]>-0.9999f && q[23]<0.9999f)))return 0;
            const float depth=projected?32.0f/(1.0f-q[23]):q[23];
            if(!(depth>16.0f && depth<limit) || !isfinite(depth))return 0;
            if(dissolves){
                const double x=(q[20]-view->cx)/view->fx,y=(q[21]-view->cy)/view->fy;
                const double den=view->yaw_cosine-x*view->yaw_sine;
                // This bounds the split corners' inverse yaw and Panini denominator away from singularities.
                if(!(fabs(x)<=16.0 && fabs(y)<=16.0 && den>=0.25 && den<=4.0 &&
                     q[22]>=1.0e-10f && q[22]<=1.0e6f))return 0;
            }
        }
        actual=1;
    }
    return actual;
}

/* Auxiliary meshes have actual camera-space points and affine world attributes, not projected GP0 coordinates. */
static int camera_aux_triangle(CameraBatchBuffer *buffer,int *count,const float *triangle,int stride,int flat_from,
                               const PsxCameraRay camera[3],PsxCameraProjection lens,double half_x,double half_y) {
    PsxCameraRay turned[3];
    for(int i=0;i<3;++i)turned[i]=psx_camera_turn(lens,camera[i]);
    PsxViewCorner pieces[PSX_VIEW_PIECES_MAX];
    int reuse[PSX_VIEW_PIECES_MAX];
    int produced=psx_view_split_triangle_reuse(turned,half_x,half_y,pieces,reuse);
    if(produced<0){
        double cell=0.0;
        for(int i=0;i<3;++i){
            if(turned[i].z<=0.0)return 0;
            const double next=psx_view_projection_strip(turned[i].x/turned[i].z);
            if(i && next!=cell)return 0;
            cell=next;
        }
        if(!camera_batch_room(buffer,(size_t)(*count+3)*stride))return 0;
        memcpy(buffer->vertices+(size_t)*count*stride,triangle,(size_t)3*stride*sizeof(float));
        *count+=3;return 1;
    }
    if(!camera_batch_room(buffer,(size_t)(*count+produced)*stride))return 0;
    for(int i=0;i<produced;++i){
        float *vertex=buffer->vertices+(size_t)*count*stride;
        if (reuse[i]>=0) {
            memcpy(vertex,vertex-(size_t)(i-reuse[i])*stride,(size_t)stride*sizeof(float));
            ++*count;
            continue;
        }
        for(int j=0;j<flat_from;++j)vertex[j]=(float)camera_batch_value(triangle,stride,j,pieces[i]);
        if(flat_from<stride)memcpy(vertex+flat_from,triangle+flat_from,(size_t)(stride-flat_from)*sizeof(float));
        ++*count;
    }
    return 1;
}
