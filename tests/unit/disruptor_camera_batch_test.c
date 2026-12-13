#include "gpu_view_projection.h"
#include "game/render/night_terrain_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PsxCameraProjection view_lens(int mode,float width,float horizon,float fx,float fy) {
    return psx_camera_projection(atan((horizon-120.0)/fy),fx,fy,width*0.5,
                                 psx_camera_compression(mode,width*0.5,fx));
}

#include "gpu_gl_view_projection.c.inc"

static void require(int condition,const char *message) {
    if(!condition){fprintf(stderr,"%s\n",message);exit(1);}
}

static void vertex(float out[30],float x,float y,float q,float u,float group,int temporal) {
    memset(out,0,30*sizeof(float));
    out[0]=out[20]=x;out[1]=out[21]=y;out[2]=u;
    out[19]=3.0f;out[22]=q;out[23]=temporal?1.0f-32.0f*q/80.0f:80.0f/q;out[28]=group;
}

static void test_shared_edge(int temporal,int palette) {
    float source[9*30];CameraBatchBuffer buffer={0};
    const float middle=64.0f*0.2f/0.6f;
    vertex(source+0*30,20,120,0.8f,0,1,temporal);
    vertex(source+1*30,300,120,0.4f,64,1,temporal);
    vertex(source+2*30,160,200,0.6f,middle,1,temporal);
    vertex(source+3*30,20,120,0.8f,0,2,temporal);
    vertex(source+4*30,160,120,0.6f,middle,2,temporal);
    vertex(source+5*30,160,40,0.6f,middle,2,temporal);
    vertex(source+6*30,160,120,0.6f,middle,2,temporal);
    vertex(source+7*30,300,120,0.4f,64,2,temporal);
    vertex(source+8*30,160,40,0.6f,middle,2,temporal);
    for(int i=0;i<3;++i){float *v=source+i*30;v[11]=(float)palette;v[7]=2.0f*v[2]+10.0f;v[27]=3.0f*v[2]-20.0f;}
    const CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,temporal);
    int count=9;
    const float *result=camera_split_batch(&buffer,source,&count,1,30,&view);
    require(result!=source && count>9,"the actual display batch is split into projective strips");
    unsigned seen[25]={0};int edge_vertices=0;
    for(int i=0;i<count;++i){
        const float *v=result+i*30;
        require(v[28]==1.0f || v[28]==2.0f,"a split vertex retains its source triangle group");
        const int expected_flow=v[28]==1.0f;
        require(psx_world_flow_material_vertex(v)==expected_flow && (!expected_flow || v[11]==(float)palette),
                "a split vertex retains its source material classification");
        if(fabs(v[21]-120.0)>0.0001)continue;
        const double t=(v[20]-20.0)/280.0;
        if(t<0.0 || t>1.0)continue;
        const double q=0.8*(1.0-t)+0.4*t,u=64.0*0.4*t/q;
        const double depth=temporal?1.0-32.0*q/80.0:80.0/q;
        require(fabs(v[22]-q)<0.0001 && fabs(v[2]-u)<0.001 && fabs(v[23]-depth)<0.001,
                "T-junction vertices inherit identical perspective UV and source depth");
        if(expected_flow)require(fabs(v[7]-(2.0*u+10.0))<0.002 && fabs(v[27]-(3.0*u-20.0))<0.003,
                "world flow coordinates survive the same perspective strip cuts as ordinary UVs");
        const double strip=(v[20]-160.0)/12.0;
        const int index=(int)round(strip)+12;
        if(index>=0 && index<25 && fabs(strip-round(strip))<0.00001)seen[index]|=v[28]==1.0f?1u:2u;
        ++edge_vertices;
    }
    int common=0;
    for(int i=0;i<25;++i)if(seen[i]==3u)++common;
    require(edge_vertices>30 && common>=20,"both neighboring faces cut the same long edge at the same strip boundaries");
    camera_batch_release(&buffer);
}

static void require_indexed_vertices(const CameraIndexDraw *draw,const float *expanded,int count);

static void test_near_flow_coordinates(int palette) {
    const PsxCameraRay points[3]={{-1.0,-0.2,2.0},{1.0,-0.2,2.0},{0.0,1.0,-0.5}};
    const CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,0);
    float source[3*30];CameraBatchBuffer buffer={0};
    for(int i=0;i<3;++i){
        float *v=source+i*30;const PsxCameraRay p=points[i];
        vertex(v,(float)(160+96*p.x/p.z),(float)(120+128*p.y/p.z),(float)p.z,0,1,0);
        v[19]=4.0f;v[11]=(float)palette;v[7]=(float)(2*p.x+p.z);v[27]=(float)(3*p.y-p.z);
    }
    int count=3;
    const float *result=camera_split_batch(&buffer,source,&count,1,30,&view);
    require(result!=source && count>3,"the near flow triangle is clipped into visible pieces");
    CameraIndexBuffer compact={0};CameraIndexDraw indexed={0};
    require(camera_index_append(&compact,source,3,1,30,&view,0,0,&indexed)==1,
            "indexed near-plane flow geometry uses the same clip");
    require_indexed_vertices(&indexed,result,count);
    camera_index_release(&compact);
    for(int i=0;i<count;++i){
        const float *v=result+i*30;const double z=v[22],x=(v[20]-160.0)*z/96.0,y=(v[21]-120.0)*z/128.0;
        require(v[11]==(float)palette && psx_world_flow_material_vertex(v),
                "near clipping preserves the source material classification");
        require(fabs(v[7]-(2*x+z))<0.002 && fabs(v[27]-(3*y-z))<0.002,
                "near clipping preserves linear world coordinates in homogeneous space");
    }
    camera_batch_release(&buffer);
}

static void require_indexed_vertices(const CameraIndexDraw *draw,const float *expanded,int count) {
    require(draw->count==count,"indexed and expanded streams have the same logical triangle count");
    for(int i=0;i<count;++i){
        require(!memcmp(camera_draw_vertex(draw,NULL,i,30),expanded+(size_t)i*30,30*sizeof(float)),
                "each indexed corner exactly preserves the expanded record and flat attributes");
        if(draw->reverse_index!=SIZE_MAX){
            const size_t reverse=draw->reverse_index+(size_t)(count-3-i/3*3+i%3);
            require(draw->buffer->indices[reverse]==draw->buffer->indices[draw->first_index+(size_t)i],
                    "reversed depth order preserves every triangle's winding and corner identity");
        }
    }
}

static void test_direct_indexed(int temporal) {
    float source[9*30];
    const CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,temporal);
    for(int i=0;i<9;++i){
        const float x=(float)(i%3==0?20:i%3==1?300:160),y=(float)(i%3==2?200:90);
        vertex(source+i*30,x,y,i<3?0.4f:0.8f,(float)(i*7),i<6?1.0f:2.0f,temporal);
        source[i*30+24]=-65536.0f;
        if(i<3)source[i*30+19]=0.0f;
    }
    CameraBatchBuffer expanded={0};
    CameraIndexBuffer compact={0};
    CameraIndexDraw first={0},second={0},unchanged={0};
    int count=9;
    const float *expected=camera_split_batch(&expanded,source,&count,1,30,&view);
    require(expected!=source && count>9,"mixed batches contain an unchanged prefix and split triangles");
    require(camera_index_append(&compact,source,9,1,30,&view,temporal?2:1,INT_MAX,&first)==1,
            "the index builder retains a clipped batch as a span");
    require(compact.vertex_count<(size_t)count && first.reverse_index!=SIZE_MAX,
            "reused fan corners are not written twice, and the depth order has a reversed stream");
    require_indexed_vertices(&first,expected,count);
    const size_t first_vertices=compact.vertex_count,first_indices=compact.index_count;
    require(camera_index_append(&compact,source,9,1,30,&view,0,0,&second)==1 &&
            second.first_index==first_indices && compact.vertex_count==first_vertices*2,
            "a second command appends absolute indices without invalidating the first one");
    require_indexed_vertices(&first,expected,count);
    require_indexed_vertices(&second,expected,count);
    CameraBatchView linear=view;linear.lens.compression=0.0;
    require(camera_index_append(&compact,source,9,1,30,&linear,0,0,&unchanged)==0 && !unchanged.buffer,
            "a camera without compression uses the original command without an index span");
    require(!camera_index_room(&compact,CAMERA_INDEX_WORD_LIMIT,0,30),
            "the bounded arena rejects excessive memory requests");
    const size_t bytes=camera_index_pack(&compact,30);
    require(bytes==compact.vertex_count*30*sizeof(float)+compact.index_count*sizeof(uint32_t) &&
            !memcmp((const char *)compact.storage.vertices+compact.index_offset,compact.indices,
                    compact.index_count*sizeof(uint32_t)),
            "one upload packs the exact compact vertex data and index stream at a stable offset");
    require_indexed_vertices(&first,expected,count);
    require_indexed_vertices(&second,expected,count);
    camera_index_reset(&compact);
    require(!compact.vertex_count && !compact.index_count && compact.storage.capacity,
            "reset recycles the allocation instead of discarding capacity");
    for(int i=0;i<3;++i){source[i*30+19]=4.0f;source[i*30+22]=-1.0f;}
    int clipped_count=3;
    (void)camera_split_batch(&expanded,source,&clipped_count,1,30,&view);
    require(clipped_count==0 && camera_index_append(&compact,source,3,1,30,&view,0,0,&unchanged)==1 &&
            unchanged.count==0 && !compact.vertex_count && !compact.index_count,
            "a fully clipped near triangle has an empty logical span, not a stale draw");
    camera_index_release(&compact);
    camera_batch_release(&expanded);
}

static void test_fill_depth_proof(void) {
    float batch[6*30];
    const CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,0);
    for(int i=0;i<6;++i){
        vertex(batch+i*30,(float)(40+50*(i%3)),(float)(80+20*(i%3)),0.5f,4.0f,0.0f,0);
        batch[i*30+28]=0.0f;
        batch[i*30+23]=512.0f;
        if(i>=3)batch[i*30+19]=7.0f;
    }
    require(camera_fill_depth_first(batch,6,30,0,1024.0f,&view),
            "ordinary world depth can precede its grown copy when every corner is before the dissolve band");
    require(!camera_fill_depth_first(batch,6,30,0,512.0f,&view) &&
            !camera_fill_depth_first(batch,6,30,0,1024.0f,NULL),
            "a finite dissolve limit requires the source-depth projection and conservative depth margin");
    batch[2*30+13]=2.0f;
    require(!camera_fill_depth_first(batch,6,30,0,INFINITY,&view),"sprite fog is not an ordinary opaque overwrite");
    batch[2*30+13]=0.0f;batch[1*30+28]=-1.0f;
    require(!camera_fill_depth_first(batch,6,30,0,INFINITY,&view),"special materials retain their filler order");
    batch[1*30+28]=0.0f;batch[0*30+19]=4.0f;
    require(!camera_fill_depth_first(batch,6,30,0,INFINITY,&view),"near faces retain their filler order");
    for(int i=0;i<3;++i)batch[i*30+19]=4.0f;
    require(camera_fill_depth_first(batch,6,30,0,512.0f,&view),"ordinary close faces have no distance dissolve");
    for(int i=0;i<3;++i)batch[i*30+19]=3.0f;
    for(int i=0;i<3;++i)batch[i*30+23]=1.0f-32.0f/512.0f;
    require(camera_fill_depth_first(batch,6,30,1,1024.0f,&view) &&
            !camera_fill_depth_first(batch,6,30,1,512.0f,&view),
            "the intermediate depth slot is converted to the original camera depth before testing the limit");
    require(!camera_fill_depth_first(batch+3*30,3,30,1,1024.0f,&view),"a grown-only batch has no useful ordinary prepass");
    for(int i=0;i<3;++i)batch[i*30+23]=0.999999f;
    require(camera_fill_depth_first(batch,6,30,1,512.0f,&view),"equal far order sentinels never activate the fade varying");
    batch[2*30+23]=1.0f-32.0f/512.0f;
    require(!camera_fill_depth_first(batch,6,30,1,1024.0f,&view),"mixed source and far order retain the original placement");
    for(int i=0;i<3;++i)batch[i*30+23]=1.0f-32.0f/512.0f;
    batch[20]=100000.0f;
    require(!camera_fill_depth_first(batch,6,30,1,1024.0f,&view),"unbounded source projection is not used to prove a fade limit");
    CameraBatchView singular=view;
    singular.yaw_sine=singular.yaw_cosine=0.7071067811865476;
    batch[20]=(float)(singular.cx+singular.fx);
    require(!camera_fill_depth_first(batch,6,30,1,1024.0f,&singular),
            "a genuinely vanishing yaw denominator cannot prove a bounded source depth");
}

static void test_auxiliary(void) {
    CameraBatchBuffer buffer={0};
    // Triton's terrain crosses several grid lines entirely inside the planar centre.
    const PsxCameraRay terrain[3]={{-485,548,720},{-469,516,667},{-547,540,707}};
    const float face[9]={-485,548,720,-469,516,667,-547,540,707};
    int vertices=0;
    require(camera_aux_triangle(&buffer,&vertices,face,3,3,terrain,psx_camera_projection(0,96,128,160,0.5),1.66551,0.9375)
            && vertices==3 && !memcmp(buffer.vertices,face,sizeof(face)),
            "an uncut central face must not reject the entire sky terrain");
    const float triangle[15]={-2,-0.5f,1,0,0,2,-0.3f,1,1,0,0.1f,0.2f,-0.2f,0,1};
    const PsxCameraRay points[3]={{-2,-0.5,1},{2,-0.3,1},{0.1,0.2,-0.2}};
    const double pitches[3]={0.0,0.5,-0.5};
    for(int angle=0;angle<3;++angle){
        const PsxCameraProjection lens=psx_camera_projection(pitches[angle],96.0,128.0,160.0,0.5);
        int count=0;
        require(camera_aux_triangle(&buffer,&count,triangle,5,5,points,lens,1.8,1.0) && count>3,
                "the actual auxiliary mesh path clips the view plane and splits long edges");
        for(int i=0;i<count;i+=3){
            double left=100,right=-100;
            for(int j=0;j<3;++j){
                const float *v=buffer.vertices+(i+j)*5;
                const PsxCameraRay point={v[0],v[1],v[2]};
                const PsxCameraRay turned=psx_camera_turn(lens,point);
                require(turned.z>0.0,"no auxiliary vertex stays behind the turned camera");
                const double u=turned.x/turned.z;left=fmin(left,u);right=fmax(right,u);
            }
            require(right-left<=1.0/PSX_CAMERA_STRIPS_PER_UNIT+0.0001,"auxiliary triangles use the same projection strips");
        }
    }
    camera_batch_release(&buffer);
}

static void test_translucent_auxiliary(void) {
    CameraBatchBuffer buffer={0};
    const float triangle[27]={-2,0,1,0,0,0,0,0,65535, 2,0,1,0,0,1,0,1,65535, 0,1,1,0,0,0.5f,1,2,65535};
    const PsxCameraRay points[3]={{-2,0,1},{2,0,1},{0,1,1}};
    const PsxCameraProjection lens=psx_camera_projection(0,96,128,160,0.5);
    int count=0,interior=0;double area=0.0;
    require(camera_aux_triangle(&buffer,&count,triangle,9,7,points,lens,2.5,1.0) && count>3,
            "a translucent terrain face is split and its material is retained");
    for(int i=0;i<count;i+=3){
        const float *a=buffer.vertices+i*9,*b=a+9,*c=b+9;
        area+=fabs((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]))*0.5;
        for(int j=0;j<3;++j){
            const float *v=a+j*9;
            require(fabs(v[5]-(v[0]+2.0)/4.0)<0.0001 && fabs(v[6]-v[1])<0.0001,
                    "decoded per-corner translucent coordinates interpolate independently of material");
            require(v[7]==0.0f && v[8]==65535.0f,"the translucent material stays flat");
            if(v[5]>0.08f && v[5]<0.92f)++interior;
        }
    }
    require(interior>0 && fabs(area-2.0)<0.0001,"the opacity gradient and full face area survive strip clipping");
    camera_batch_release(&buffer);
}

static void test_msaa_depth_plane(void) {
    const double samples[4][2]={{0.375,0.125},{0.875,0.375},{0.125,0.625},{0.625,0.875}};
    unsigned kept=0;
    for(int i=0;i<4;++i){
        const double reciprocal=psx_camera_sample_reciprocal(0.1,0.04,-0.02,0.5,0.5,samples[i][0],samples[i][1]);
        if(10.0>=1.0/reciprocal)kept|=1u<<i;
    }
    require(kept==3u,"a tilted reciprocal-depth plane keeps only the two individually visible MSAA samples");
}

typedef struct {
    int lookups, uploads, allocations;
    int unavailable, allocation_failed, upload_failed;
} TerrainProbe;

static TerrainProbe terrain_probe;
static const PsxNightVertex terrain_vertices[] = {
    {{0, 1, 0}, {0, 0}, 0, 1}, {{1, 2, 0}, {1, 1}, 0, 1}, {{1, 4, 1}, {1, 1}, 0, 1},
    {{0, 1, 0}, {0, 0}, 0, 0xFFFFu}, {{1, 2, 0}, {1, 1}, 1, 0xFFFFu}, {{1, 3, 1}, {1, 1}, 2, 0xFFFFu},
};

static const PsxNightVertex *terrain_lookup(int area, int *count) {
    ++terrain_probe.lookups;
    *count = area > 0 && !terrain_probe.unavailable ? 6 : 0;
    return *count ? terrain_vertices : NULL;
}

static int terrain_upload(void *context, const PsxNightVertex *vertices, int count) {
    TerrainProbe *probe = (TerrainProbe *)context;
    ++probe->uploads;
    require(vertices == terrain_vertices && count == 6, "the original mesh upload receives the full immutable source");
    return !probe->upload_failed;
}

static void *terrain_resize(void *buffer, size_t bytes) {
    ++terrain_probe.allocations;
    return terrain_probe.allocation_failed ? NULL : realloc(buffer, bytes);
}

static void terrain_tick(NightTerrainCache *mesh, int area, uint64_t now, int wants_source) {
    if (night_terrain_needs_refresh(mesh, area, wants_source))
        night_terrain_refresh(mesh, area, now, terrain_lookup, terrain_upload, &terrain_probe, terrain_resize);
}

static void test_terrain_retry(void) {
    NightTerrainCache mesh = {0};
    const uint64_t now = (uint64_t)UINT32_MAX - 100u;
    terrain_probe.allocation_failed = 1;
    terrain_tick(&mesh, 7, now, 1);
    require(mesh.count == 6 && mesh.solid_count == 3 && mesh.ceiling == 4.0f && !night_terrain_source_ready(&mesh),
            "a CPU allocation failure leaves the valid original GPU mesh available");
    require(night_terrain_needs_refresh(&mesh, 7, 1) && !night_terrain_needs_refresh(&mesh, 7, 0),
            "only a compressed view retries the missing CPU copy of an uploaded mesh");
    terrain_tick(&mesh, 7, now + 499u, 1);
    require(terrain_probe.lookups == 1, "the retry delay survives the 32-bit timer boundary");
    terrain_probe.unavailable = 1;
    terrain_tick(&mesh, 7, now + 500u, 1);
    require(terrain_probe.lookups == 2 && mesh.count == 6 && !mesh.source_count,
            "a provider miss on a source retry preserves the GPU mesh and keeps the CPU copy pending");
    terrain_probe.unavailable = terrain_probe.allocation_failed = 0;
    terrain_tick(&mesh, 7, now + 1000u, 1);
    require(night_terrain_source_ready(&mesh) && !memcmp(mesh.source, terrain_vertices, sizeof terrain_vertices) &&
                terrain_probe.lookups == 3 && terrain_probe.uploads == 1 && terrain_probe.allocations == 2,
            "the missing CPU copy recovers in the same area without another GPU upload");
    terrain_tick(&mesh, 7, now + 1001u, 1);
    require(terrain_probe.lookups == 3, "a complete cache has no retry work in the render loop");

    terrain_probe.unavailable = 1;
    terrain_tick(&mesh, 8, now + 1001u, 1);
    require(mesh.area == 8 && !mesh.count && !mesh.source_count && night_terrain_needs_refresh(&mesh, 8, 0),
            "a missing new area does not keep the previous room or mark the pending room ready");
    terrain_probe.unavailable = 0;
    terrain_tick(&mesh, 8, now + 1500u, 1);
    require(terrain_probe.lookups == 4, "a new area's failed lookup is throttled too");
    terrain_probe.upload_failed = 1;
    terrain_tick(&mesh, 8, now + 1501u, 1);
    require(!mesh.count && !mesh.source_count, "a failed GPU upload leaves the area's loading state pending");
    terrain_probe.upload_failed = 0;
    terrain_tick(&mesh, 8, now + 2001u, 1);
    require(mesh.area == 8 && mesh.count == 6 && mesh.source_count == 6 && terrain_probe.uploads == 3,
            "a missing area and a failed upload both recover without an area transition");
    terrain_probe.unavailable = 1;
    terrain_tick(&mesh, 9, now + 2002u, 1);
    terrain_probe.unavailable = 0;
    terrain_tick(&mesh, 10, now + 2003u, 1);
    require(mesh.area == 10 && mesh.count == 6 && mesh.source_count == 6,
            "a different area does not wait for the previous area's retry deadline");
    terrain_tick(&mesh, 0, now + 2004u, 1);
    require(!mesh.area && !mesh.count && !mesh.source_count && terrain_probe.lookups == 9,
            "area zero still requests host geometry, but never renders a stale area");
    free(mesh.source);
}

int main(void) {
    test_shared_edge(0,228);test_shared_edge(1,228);test_near_flow_coordinates(228);
    test_shared_edge(0,264);test_shared_edge(1,264);test_near_flow_coordinates(264);
    test_direct_indexed(0);test_direct_indexed(1);
    test_fill_depth_proof();
    test_auxiliary();test_translucent_auxiliary();test_msaa_depth_plane();
    test_terrain_retry();
    return 0;
}
