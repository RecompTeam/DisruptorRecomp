#ifndef PSX_CAMERA_CLIP_H
#define PSX_CAMERA_CLIP_H

#include "gpu_view_projection.h"
#include <string.h>

#define PSX_VIEW_POLYGON_MAX 8
#define PSX_VIEW_STRIP_MAX 72
#define PSX_VIEW_PIECES_MAX (PSX_VIEW_STRIP_MAX * (PSX_VIEW_POLYGON_MAX - 2) * 3)

typedef struct PsxViewCorner { double weights[3]; } PsxViewCorner;

static inline int psx_view_equal(PsxViewCorner first,PsxViewCorner second) {
    return fabs(first.weights[0]-second.weights[0])+fabs(first.weights[1]-second.weights[1])+
        fabs(first.weights[2]-second.weights[2])<=1e-12;
}

static inline int psx_view_append(PsxViewCorner *output,int count,PsxViewCorner corner) {
    if(count && psx_view_equal(output[count-1],corner))return count;
    if(count>=PSX_VIEW_POLYGON_MAX)return -1;
    output[count]=corner;return count+1;
}

static inline double psx_view_mix(PsxViewCorner corner, const double values[3]) {
    return corner.weights[0]*values[0]+corner.weights[1]*values[1]+corner.weights[2]*values[2];
}

/* Convert a point on a clipped edge to screen weights for affine varyings before bending the screen. */
static inline PsxViewCorner psx_view_affine_weights(PsxViewCorner corner, const double depth[3]) {
    const double divisor = psx_view_mix(corner, depth);
    if (divisor > 1e-8 && depth[0] >= 0.0 && depth[1] >= 0.0 && depth[2] >= 0.0) {
        for (int i = 0; i < 3; ++i) corner.weights[i] *= depth[i] / divisor;
    }
    return corner;
}

/* The starting triangle and each preceding clip have already removed adjacent duplicate corners. */
static inline int psx_view_clip_distances(const PsxViewCorner *source, int count, const double *distances,
                                           int inside, PsxViewCorner *output) {
    if (!inside) return 0;
    if (inside==count) {
        memcpy(output,source,(size_t)count*sizeof(*output));
        return count>1 && psx_view_equal(output[0],output[count-1])?count-1:count;
    }
    int used=0;
    PsxViewCorner prior=source[count-1];
    double before=distances[count-1];
    for (int i=0;i<count;++i) {
        const PsxViewCorner current=source[i];
        const double after=distances[i];
        if ((before>=0.0)!=(after>=0.0)) {
            const double t=before/(before-after);
            PsxViewCorner middle;
            for(int j=0;j<3;++j) middle.weights[j]=prior.weights[j]+(current.weights[j]-prior.weights[j])*t;
            used=psx_view_append(output,used,middle);
            if(used<0)return -1;
        }
        if(after>=0.0) {
            used=psx_view_append(output,used,current);
            if(used<0)return -1;
        }
        prior=current; before=after;
    }
    return used>1 && psx_view_equal(output[0],output[used-1])?used-1:used;
}

/* Each clipping plane is linear in the source triangle's barycentric coordinates. */
static inline int psx_view_clip_plane(const PsxViewCorner *source, int count, const double values[3],
                                      PsxViewCorner *output) {
    double distances[PSX_VIEW_POLYGON_MAX];
    int inside=0;
    for(int i=0;i<count;++i) {
        distances[i]=psx_view_mix(source[i],values);
        inside+=distances[i]>=0.0;
    }
    return psx_view_clip_distances(source,count,distances,inside,output);
}

/* The central plane is a single strip for both the splitter and the auxiliary mesh fallback. */
static inline double psx_view_projection_strip(double u) {
    return fabs(u)<=PSX_CAMERA_PLANAR_EDGE ? 0.0 : floor(u*PSX_CAMERA_STRIPS_PER_UNIT);
}

/* -1 keeps the uncut triangle, 0 means outside the display. The result covers the same area in independent projective strips. */
static inline int psx_view_split_triangle_reuse(const PsxCameraRay points[3], double half_x, double half_y,
                                                PsxViewCorner output[PSX_VIEW_PIECES_MAX], int *reuse) {
    const double grid=PSX_CAMERA_STRIPS_PER_UNIT;
    int min_cell=(int)floor(-half_x*grid)-1, max_cell=(int)floor(half_x*grid)+1;
    if(max_cell-min_cell+1>PSX_VIEW_STRIP_MAX) return -1;
    const double vertical=half_y+0.02;
    int same=1, cell=0;
    for(int i=0;i<3;++i) {
        if(points[i].z<=0.0) {same=0;break;}
        const double u=points[i].x/points[i].z;
        if(!isfinite(u) || fabs(u)>half_x+1.0/grid || fabs(points[i].y/points[i].z)>vertical) {same=0;break;}
        const int next=(int)psx_view_projection_strip(u);
        if(i==0) cell=next; else if(next!=cell) {same=0;break;}
    }
    if(same) return -1;
    PsxViewCorner vertical_poly[PSX_VIEW_POLYGON_MAX]={{{1.0,0.0,0.0}},{{0.0,1.0,0.0}},{{0.0,0.0,1.0}}};
    PsxViewCorner clipped[PSX_VIEW_POLYGON_MAX], piece[PSX_VIEW_POLYGON_MAX];
    double upper[3], lower[3], front[3];
    for(int i=0;i<3;++i) { upper[i]=vertical*points[i].z+points[i].y; lower[i]=vertical*points[i].z-points[i].y; }
    for(int i=0;i<3;++i)front[i]=points[i].z-1e-8;
    int count=3;
    const int original = front[0]>=0.0 && front[1]>=0.0 && front[2]>=0.0 &&
         upper[0]>=0.0 && upper[1]>=0.0 && upper[2]>=0.0 && lower[0]>=0.0 && lower[1]>=0.0 && lower[2]>=0.0;
    if(!original) {
        count=psx_view_clip_plane(vertical_poly,3,front,clipped);
        if(count<=0) return count;
        count=psx_view_clip_plane(clipped,count,upper,piece);
        if(count<=0)return count;
        count=psx_view_clip_plane(piece,count,lower,vertical_poly);
        if(count<=0) return count;
    }
    double min_u=half_x+2.0, max_u=-half_x-2.0;
    const double xs[3]={points[0].x,points[1].x,points[2].x}, zs[3]={points[0].z,points[1].z,points[2].z};
    int bounded=1;
    for(int i=0;i<count;++i) {
        const double z=original ? zs[i] : psx_view_mix(vertical_poly[i],zs);
        if(z<=1e-8){bounded=0;break;}
        const double u=(original ? xs[i] : psx_view_mix(vertical_poly[i],xs))/z;
        if(u<min_u)min_u=u;
        if(u>max_u)max_u=u;
    }
    if(bounded) {
        if(min_u>(max_cell+1)/grid || max_u<min_cell/grid) return 0;
        if(min_u*grid>min_cell)min_cell=(int)floor(min_u*grid);
        if(max_u*grid<max_cell)max_cell=(int)floor(max_u*grid);
    }
    int used=0, prior_fan=0;
    for(int strip=min_cell;strip<=max_cell;++strip) {
        const double left=strip/grid,right=(strip+1)/grid;
        int left_inside=0,right_inside=0;
        double left_distances[PSX_VIEW_POLYGON_MAX],right_distances[PSX_VIEW_POLYGON_MAX];
        for(int i=0;i<3;++i) {lower[i]=points[i].x-left*points[i].z;upper[i]=right*points[i].z-points[i].x;}
        for(int i=0;i<count;++i) {
            left_distances[i]=original ? lower[i] : psx_view_mix(vertical_poly[i],lower);
            right_distances[i]=original ? upper[i] : psx_view_mix(vertical_poly[i],upper);
            left_inside+=left_distances[i]>=0.0;right_inside+=right_distances[i]>=0.0;
        }
        if(!left_inside||!right_inside) continue;
        int corners=psx_view_clip_distances(vertical_poly,count,left_distances,left_inside,clipped);
        if(corners<0)return -1;
        if(corners==0) continue;
        corners=left_inside==count && corners==count ?
            psx_view_clip_distances(clipped,corners,right_distances,right_inside,piece) :
            psx_view_clip_plane(clipped,corners,upper,piece);
        if(corners<0)return -1;
        if(corners<3) continue;
        const int fan=used;
        int shared[PSX_VIEW_POLYGON_MAX];
        if(reuse) for(int i=0;i<corners;++i) {
            shared[i]=-1;
            // Only reuse bit-identical weights from this triangle's preceding strip.
            for(int j=prior_fan;j<fan;j+=j<prior_fan+2?1:3)
                if(!memcmp(piece+i,output+j,sizeof(*piece))) {shared[i]=j;break;}
        }
        prior_fan=fan;
        for(int i=1;i+1<corners;++i) {
            if(used+3>PSX_VIEW_PIECES_MAX) return -1;
            if(reuse) {
                reuse[used]=i>1?fan:shared[0];
                reuse[used+1]=i>1?used-1:shared[i];
                reuse[used+2]=shared[i+1];
            }
            output[used++]=piece[0];output[used++]=piece[i];output[used++]=piece[i+1];
        }
    }
    return used;
}

static inline int psx_view_split_triangle(const PsxCameraRay points[3],double half_x,double half_y,
                                          PsxViewCorner output[PSX_VIEW_PIECES_MAX]) {
    return psx_view_split_triangle_reuse(points,half_x,half_y,output,NULL);
}

#endif
