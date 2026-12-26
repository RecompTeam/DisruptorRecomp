#include "gpu_view_projection.h"
#include "game/render/night_terrain_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PsxCameraProjection view_lens(int mode,float width,float horizon,float fx,float fy) {
    return psx_camera_projection(atan((horizon-120.0)/fy),fx,fy,width*0.5,
                                 psx_camera_compression(mode,width*0.5,fx));
}

#define TEMPORAL_CUT_IDENTITY UINT64_C(0x1000000000000000)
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
    float limited[9*30+1]={0};
    limited[9*30]=42.0f;
    CameraBatchBuffer borrowed={limited,9*30,0,1};
    int limited_count=9;
    require(camera_split_batch(&borrowed,source,&limited_count,1,30,&view)==source && borrowed.warned &&
            limited_count==9 && borrowed.vertices==limited && limited[9*30]==42.0f,
            "a full borrowed buffer returns the original batch without extending the scratch range");
    camera_batch_release(&borrowed);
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

static void test_temporal_cut_points(void) {
    CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,1);
    CameraBatchBuffer expanded={0};
    CameraIndexBuffer compact={0};
    CameraIndexDraw draw={0};
    float source[9*30];
    for(int i=0;i<9;++i){
        float *v=source+i*30;
        vertex(v,161,120,0.8f+(float)i*0.02f,(float)i,0,1);
        v[23]=0.999999f;
    }
    source[30+27]=1.0f;  /* Sky columns move in the vertex shader. */
    source[8*30]=source[8*30+20]=161.001f;
    int count=9;
    const float *kept=camera_split_batch(&expanded,source,&count,1,30,&view);
    require(count==6 && !memcmp(kept,source,90*sizeof(float)) && !memcmp(kept+90,source+180,90*sizeof(float)),
            "retain sky and distinct positions around a collapsed temporal triangle");
    require(camera_index_append(&compact,source,9,1,30,&view,2,INT_MAX,&draw)==1,
            "collapsed points are omitted from indexed draws too");
    require_indexed_vertices(&draw,kept,count);
    float *point=source+90;
    view.temporal=0;
    require(camera_index_append(&compact,point,3,1,30,&view,0,0,&draw)==0,"leave native geometry unchanged");
    uint64_t ids[9]={0,0,0,TEMPORAL_CUT_IDENTITY,TEMPORAL_CUT_IDENTITY,TEMPORAL_CUT_IDENTITY,0,0,0};
    view.native_ids=ids;
    point[23]=240.0f;
    point[0]=175.0f;
    float original[9*30], expected[6*30];
    memcpy(original,source,sizeof original);
    memcpy(expected,original,90*sizeof(float));
    memcpy(expected+90,original+180,90*sizeof(float));
    count=9;
    kept=camera_split_batch(&expanded,source,&count,1,30,&view);
    require(count==6 && !memcmp(kept,expected,sizeof expected),"omit only the native cut copy");
    require(camera_index_append(&compact,source,9,1,30,&view,1,INT_MAX,&draw)==1,"native indexed cut");
    require_indexed_vertices(&draw,expected,6);
    require(!memcmp(source,original,sizeof original),"both camera paths preserve every canonical attribute");
    view.native_ids=ids+3;
    require(camera_index_append(&compact,point,3,1,30,&view,1,INT_MAX,&draw)==1 && draw.count==0,"empty native draw");
    ids[4]=0;
    require(camera_index_append(&compact,point,3,1,30,&view,1,INT_MAX,&draw)==0,"preserve mixed identities");
    view.temporal=1;
    point[23]=0.5f;
    require(camera_index_append(&compact,point,3,1,30,&view,0,0,&draw)==0,"retain a corner with real depth");
    point[23]=0.999999f;
    point[30+19]=4.0f;
    require(camera_index_append(&compact,point,3,1,30,&view,0,0,&draw)==0,"retain mixed near-face flags");
    camera_index_release(&compact);
    camera_batch_release(&expanded);
}

static void test_native_cut_depth_order(void) {
    CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,0);
    CameraBatchBuffer expanded={0};
    CameraIndexBuffer compact={0};
    CameraIndexDraw draw={0};
    uint64_t ids[12]={TEMPORAL_CUT_IDENTITY,TEMPORAL_CUT_IDENTITY,TEMPORAL_CUT_IDENTITY};
    float source[12*30];
    const float depth[]={100,500,350,300};
    for(int i=0;i<12;++i){
        const int face=i/3;
        const float width=face==2?140.0f:face==0?0.0f:3.0f;
        float *v=source+i*30;
        vertex(v,160.0f+width*(i%3-1),120.0f+(i%3==1?width:0.0f),80.0f/depth[face],0,(float)face,0);
        v[23]=depth[face];
    }
    int count=12;
    const float *reference=camera_split_batch(&expanded,source,&count,1,30,&view);
    require(count>12,"the interior face crosses Panini strips");
    require(camera_index_append(&compact,source,12,1,30,&view,1,INT_MAX,&draw)==1 && draw.reverse_index==SIZE_MAX,
            "the uncut prefix selects forward depth order");
    require_indexed_vertices(&draw,reference,count);
    view.native_ids=ids;
    require(camera_index_append(&compact,source,12,1,30,&view,1,INT_MAX,&draw)==1 && draw.reverse_index!=SIZE_MAX,
            "the surviving endpoints select reversed depth order");
    require_indexed_vertices(&draw,reference+90,count-3);
    camera_index_release(&compact);
    camera_batch_release(&expanded);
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
    require(compact.index_size==sizeof(uint16_t) && compact.index_offset==compact.vertex_count*30*sizeof(float) &&
            bytes==compact.index_offset+compact.index_count*sizeof(uint16_t),"small draws use narrow GPU indices");
    const uint16_t *packed=(const uint16_t *)((const char *)compact.storage.vertices+compact.index_offset);
    for(size_t i=0;i<compact.index_count;++i)
        require(packed[i]==compact.indices[i],"packing preserves absolute indices including the reverse depth pass");
    require_indexed_vertices(&first,expected,count);
    require_indexed_vertices(&second,expected,count);
    float mixed[21*30];
    for(int i=0;i<7;++i)memcpy(mixed+i*90,source+((i==1 || i==4)?90:0),90*sizeof(float));
    int mixed_count=21;
    const float *mixed_vertices=camera_split_batch(&expanded,mixed,&mixed_count,1,30,&view);
    CameraIndexDraw runs={0};
    require(camera_index_append(&compact,mixed,21,1,30,&view,0,0,&runs)==1,
            "uncut runs surround two split faces");
    require_indexed_vertices(&runs,mixed_vertices,mixed_count);
    camera_index_reset(&compact);
    require(!compact.vertex_count && !compact.index_count && compact.storage.capacity,
            "reset recycles the allocation instead of discarding capacity");
    compact.vertex_count=UINT16_MAX;
    compact.index_count=1;
    compact.indices[0]=UINT16_MAX-1;
    require(camera_index_pack(&compact,1) && compact.index_size==2,"the largest narrow index avoids primitive restart");
    compact.vertex_count++;
    compact.indices[0]=UINT16_MAX;
    const size_t wide_bytes=camera_index_pack(&compact,1);
    require(wide_bytes==compact.index_offset+sizeof(uint32_t) && compact.index_size==4 &&
            !memcmp((const char *)compact.storage.vertices+compact.index_offset,compact.indices,sizeof(uint32_t)),
            "a large buffer keeps 32-bit indices even for a short draw");
    camera_index_reset(&compact);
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

static void test_terrain_fog(void) {
    const float large[3] = {65537.0f,0,0};
    require(!night_terrain_position_safe(large) && night_terrain_position_safe(terrain_vertices[0].position),
            "fall back outside the precision range of the terrain transform");
    const double half_x = 213.0 / 128.0;
    PsxCameraProjection lens = view_lens(PSX_CAMERA_PANINI,426,104,128,128);
    const int covered_row = night_terrain_fog_row(lens,half_x,316,256,1280,0);
    require(covered_row >= 0 && covered_row < 120 &&
            night_terrain_fog_row(lens,half_x,316,256,1280,3) < 0 &&
            night_terrain_fog_row(lens,half_x,316,1280,1280,0) < 0 &&
            night_terrain_fog_row(lens,2.01,316,256,1280,0) < 0,
            "clip only solid terrain without a window or a degenerate fog interval");
    PsxNightVertex triangle[3] = {0};
    require(night_terrain_fog_covers_horizon(lens,half_x,316,256,1280,0) &&
            night_terrain_below_eye(triangle,3.01f),"a solid face entirely inside the haze is redundant");
    require(!night_terrain_below_eye(triangle,3.0f) && !night_terrain_below_eye(triangle,2.99f),
            "keep the exact three-unit margin and everything nearer the horizon");
    triangle[2].position[1] = 1.0f;
    require(!night_terrain_below_eye(triangle,4.0f),"one corner at the boundary keeps the face");
    triangle[2].page = 0xffffu;
    require(!night_terrain_below_eye(triangle,12.0f),"translucent portals are never removed");
    require(!night_terrain_fog_covers_horizon(lens,half_x,316,256,1280,1.0f) &&
            !night_terrain_fog_covers_horizon(lens,half_x,316,256,1280,-0.01f) &&
            !night_terrain_fog_covers_horizon(lens,half_x,316,1280,1280,0) &&
            !night_terrain_fog_covers_horizon(lens,2.5,316,256,1280,0) &&
            !night_terrain_fog_covers_horizon(lens,half_x,1,256,1280,0),
            "window transitions, invalid fog, unsupported projections and visible sky keep the mesh");
    const double min_z = (1.0 + lens.compression * (1.0 - half_x)) /
                         (1.0 + lens.compression * (1.0 - PSX_CAMERA_PLANAR_EDGE));
    const double threshold = 1280.0 * (4.0/lens.focal_y - lens.sine*(1.0-min_z)) / (lens.cosine*min_z);
    require(!night_terrain_fog_covers_horizon(lens,half_x,threshold-0.001,256,1280,0) &&
            night_terrain_fog_covers_horizon(lens,half_x,threshold+0.001,256,1280,0),
            "keep the four-row margin on both sides of the fog threshold");
    int checked = 0, clipped = 0, pitched_up = 0, pitched_down = 0;
    for (int width = 288; width <= 512; width += 32) {
        for (int horizon = 40; horizon <= 200; horizon += 8) {
            lens = view_lens(PSX_CAMERA_PANINI,(float)width,(float)horizon,128,128);
            for (int height = 32; height <= 1280; height += 64) {
                const int row = night_terrain_fog_row(lens,width/(2.0*lens.focal_x),height,256,1280,0);
                if (row >= 0 && horizon == 104) ++pitched_up;
                if (row >= 0 && horizon == 144) ++pitched_down;
                if (row >= 0) for (int x = -width / 2; x <= width / 2; ++x) {
                    const PsxCameraRay ray = psx_camera_ray(lens,x,row-120.0);
                    const double up = -ray.y / fmax(ray.z,0.0001) * 128.0;
                    require(height*128.0/fmax(up,0.0001) >= 1280.0, "the first clipped row has no sky contribution");
                    ++clipped;
                }
                if (!night_terrain_fog_covers_horizon(lens,width/256.0,height,256,1280,0)) continue;
                const double top = lens.focal_y * lens.sine / lens.cosine;
                for (int x = 0; x <= width / 2; x += 4) {
                    const PsxCameraRay ray = psx_camera_ray(lens,x,top-4.0);
                    const double up = -ray.y / fmax(ray.z,0.0001) * 128.0;
                    require(height*128.0/fmax(up,0.0001) >= 1280.0,"four rows above the cut have zero sky visibility");
                    ++checked;
                }
            }
        }
    }
    require(clipped > 10000 && pitched_up && pitched_down, "exercise solid terrain clipping at both pitches");
    require(checked>10000,"exercise active cuts across Panini strips and camera pitches");
}

static void test_original_camera_corner(void) {
    float source[90],out[30];
    const CameraBatchView view=camera_batch_view(PSX_CAMERA_PANINI,320,160,0,120,96,128,0,1,1,0);
    for(int i=0;i<3;++i){
        vertex(source+30*i,80.f+80.f*i,120.f,0.4f+i,7.f*i,0.f,0);
        source[30*i+4]=(float)i;
        source[30*i+10]=320.f+i;
    }
    PsxCameraRay points[3],turned[3];
    require(camera_batch_points(source,30,20,0,&view,points,turned),"ordinary projected triangle");
    CameraBatchFace face=camera_batch_face(source,30,1,0,&view,points);
    for(int i=0;i<3;++i){
        PsxViewCorner corner={{0,0,0}};
        corner.weights[i]=1.0;
        camera_batch_vertex(out,source,30,1,0,&view,&face,corner);
        require(!memcmp(out,source+i*30,8*sizeof(float)) && out[10]==source[10] &&
                out[22]==source[i*30+22] && out[23]==source[i*30+23],"keep flat state and source varying data");
    }
    face.perspective=0;
    camera_batch_vertex(out,source,30,1,0,&view,&face,(PsxViewCorner){{0,1,0}});
    require(out[22]==0.f,"affine face ignores an individual corner's positive weight");
}

static void test_solid_depth_indices(void) {
    const float mark=-65536.0f;
    float vertices[9*30]={0};
    for (int i=0;i<9;++i) vertices[i*30+24]=mark;
    vertices[4*30+26]=1;
    vertices[8*30+24]=0;
    CameraIndexBuffer buffer={0};
    require(camera_index_copy_run(&buffer,vertices,9,30),"allocate indexed depth example");
    CameraIndexDraw draw={&buffer,0,SIZE_MAX,9,0,0,0,0};
    camera_index_solid_depth(&buffer,&draw,30,mark);
    require(draw.solid_count==3 && draw.depth_index==9 && buffer.index_count==18,"only a fully proven triangle is solid");
    for (unsigned i=0;i<9;++i) require(buffer.indices[i]==i,"retain colour order");
    for (unsigned i=0;i<9;++i) {
        const unsigned expected[]={0,1,2,6,7,8,3,4,5};
        require(buffer.indices[draw.depth_index+i]==expected[i],"partition preserves each corner and winding");
    }
    draw.reverse_index=9;
    buffer.storage.vertices[4*30+26]=0;
    buffer.storage.vertices[8*30+24]=mark;
    camera_index_solid_depth(&buffer,&draw,30,mark);
    require(draw.solid_count==9 && draw.depth_index==9 && buffer.index_count==18,"reuse a fully solid depth list");
    camera_index_solid_depth(&buffer,&draw,30,1.0f);
    require(!draw.solid_count && buffer.index_count==18,"an unproved range retains its normal material pass");
    for (int wide=0;wide<=1;++wide) {
        buffer.vertex_count=(size_t)UINT16_MAX+(wide?2u:0u);
        if (wide) buffer.indices[0]=buffer.indices[9]=UINT16_MAX+1u;
        require(camera_index_pack(&buffer,30)!=0 && buffer.index_size==(wide?4u:2u),"pack both index widths");
        const unsigned char *packed=(const unsigned char *)buffer.storage.vertices+buffer.index_offset;
        for(size_t index=0;index<buffer.index_count;++index) {
            uint32_t value=0;
            if (wide) memcpy(&value,packed+index*4,4);
            else {
                uint16_t narrow;
                memcpy(&narrow,packed+index*2,2);
                value=narrow;
            }
            require(value==buffer.indices[index],"packed colour and solid ranges retain the same absolute indices");
        }
    }
    camera_index_release(&buffer);
}

int main(void) {
    test_solid_depth_indices();
    test_original_camera_corner();
    test_shared_edge(0,228);test_shared_edge(1,228);test_near_flow_coordinates(228);
    test_shared_edge(0,264);test_shared_edge(1,264);test_near_flow_coordinates(264);
    test_temporal_cut_points();
    test_native_cut_depth_order();
    test_direct_indexed(0);test_direct_indexed(1);
    test_fill_depth_proof();
    test_auxiliary();test_translucent_auxiliary();test_msaa_depth_plane();
    test_terrain_retry();test_terrain_fog();
    return 0;
}
