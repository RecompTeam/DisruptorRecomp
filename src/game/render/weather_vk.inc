#include "game/render/dynamic_sky.h"
#include "game/render/jupiter_tower_atlas.h"
extern const unsigned char disruptor_sky_cloud_field[], disruptor_sky_orbit_earth[];
extern const size_t disruptor_sky_cloud_field_size, disruptor_sky_orbit_earth_size;
extern void psx_vk_sky_light(int level, float light[4]);

typedef struct {
    float frame[4], focal[4], lens[4], motion[4], palette[4], horizon[4], zenith[4], dark[4], lit[4], light[4], haze[4], deck[4], clear[4];
} VkAtmosphere;
typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;
} VkWeatherMap;

enum { VK_WEATHER_SLOTS = 32 };
static struct {
    VkSampler sampler;
    VkDescriptorPool pool;
    VkBuffer buffer;
    VkDeviceMemory memory;
    unsigned char *map;
    uint32_t stride;
    VkWeatherMap fields[2];
    VkAtmosphere current[VK_WIDE_GAME_SURF][2], replay;
    uint32_t replay_used;
} s_weather;

static void weather_destroy(void) {
    if (s_weather.pool) p_vkDestroyDescriptorPool(s_dev,s_weather.pool,NULL);
    if (s_weather.sampler) p_vkDestroySampler(s_dev,s_weather.sampler,NULL);
    for (int i=0;i<2;++i) {
        VkWeatherMap *field=&s_weather.fields[i];
        if (field->view) p_vkDestroyImageView(s_dev,field->view,NULL);
        if (field->image) p_vkDestroyImage(s_dev,field->image,NULL);
        if (field->memory) p_vkFreeMemory(s_dev,field->memory,NULL);
    }
    if (s_weather.map) p_vkUnmapMemory(s_dev,s_weather.memory);
    if (s_weather.buffer) p_vkDestroyBuffer(s_dev,s_weather.buffer,NULL);
    if (s_weather.memory) p_vkFreeMemory(s_dev,s_weather.memory,NULL);
    memset(&s_weather,0,sizeof s_weather);
}

static int weather_create(void) {
    if (s_weather.map) return 1;
    VkDescriptorPoolSize slots[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,2},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2}};
    VkDescriptorPoolCreateInfo pool={VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=2;pool.poolSizeCount=2;pool.pPoolSizes=slots;
    if (p_vkCreateDescriptorPool(s_dev,&pool,NULL,&s_weather.pool)!=VK_SUCCESS) return 0;
    VkSamplerCreateInfo sampler={VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter=sampler.minFilter=VK_FILTER_LINEAR;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.maxLod=14;
    if (p_vkCreateSampler(s_dev,&sampler,NULL,&s_weather.sampler)!=VK_SUCCESS) goto fail;
    VkPhysicalDeviceProperties props;
    p_vkGetPhysicalDeviceProperties(s_phys,&props);
    const uint32_t alignment=(uint32_t)props.limits.minUniformBufferOffsetAlignment;
    s_weather.stride=((sizeof(VkAtmosphere)+alignment-1)/alignment)*alignment;
    if (!create_mapped_buffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            (VkDeviceSize)s_weather.stride*VK_WEATHER_SLOTS*(VK_WORK_PAGES+VK_FRAMES),
            &s_weather.buffer,&s_weather.memory,(void**)&s_weather.map)) goto fail;
    return 1;
fail:
    weather_destroy();
    return 0;
}

/* Generate the same mip chain as the OpenGL cloud field. Only a level using Earth decodes its large map. */
static int weather_upload(int orbit) {
    VkWeatherMap *field=&s_weather.fields[orbit];
    if (field->set) return 1;
    if (!weather_create()) return 0;
    const unsigned char *art=orbit?disruptor_sky_orbit_earth:disruptor_sky_cloud_field;
    const size_t size=orbit?disruptor_sky_orbit_earth_size:disruptor_sky_cloud_field_size;
    int width,height;
    if (!WebPGetInfo(art,size,&width,&height) || width!=(orbit?4096:1024) || height!=(orbit?2048:1024)) return 0;
    unsigned char *pixels=WebPDecodeRGBA(art,size,&width,&height);
    if (!pixels) return 0;
    VkBuffer staging;
    VkDeviceMemory memory;
    void *mapped;
    if (!make_staging((VkDeviceSize)width*height*6,&staging,&memory,&mapped)) {WebPFree(pixels);return 0;}
    VkBufferImageCopy copy[14]={0};
    uint32_t levels=0;
    size_t bytes=0;
    const int full_width=width,full_height=height;
    for (;;) {
        VkBufferImageCopy *region=&copy[levels];
        region->bufferOffset=bytes;
        region->imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,levels,0,1};
        region->imageExtent=(VkExtent3D){width,height,1};
        memcpy((unsigned char*)mapped+bytes,pixels,(size_t)width*height*4);
        bytes+=(size_t)width*height*4;
        ++levels;
        if (width==1 && height==1) break;
        const int half_width=SDL_max(1,width/2),half_height=SDL_max(1,height/2);
        const int right=width>1?4:0,below=height>1?4*width:0;
        for (int y=0;y<half_height;++y) for (int x=0;x<half_width;++x)
            for (int channel=0;channel<4;++channel) {
                const int src=8*(y*width+x)+channel;
                pixels[(y*half_width+x)*4+channel]=(pixels[src]+pixels[src+right]+pixels[src+below]+pixels[src+below+right]+2)/4;
            }
        width=half_width;height=half_height;
    }
    WebPFree(pixels);
    VkDescriptorSetAllocateInfo alloc={VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=s_weather.pool;alloc.descriptorSetCount=1;alloc.pSetLayouts=&s_weather_layout;
    VkDescriptorSet set;
    if (!make_image_levels(levels,VK_SAMPLE_COUNT_1_BIT,VK_FORMAT_R8G8B8A8_UNORM,full_width,full_height,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_IMAGE_ASPECT_COLOR_BIT,
            &field->image,&field->memory,&field->view)) {
        free_staging(staging,memory);
        return 0;
    }
    if (p_vkAllocateDescriptorSets(s_dev,&alloc,&set)!=VK_SUCCESS) {
        free_staging(staging,memory);
        p_vkDestroyImageView(s_dev,field->view,NULL);
        p_vkDestroyImage(s_dev,field->image,NULL);
        p_vkFreeMemory(s_dev,field->memory,NULL);
        *field=(VkWeatherMap){0};
        return 0;
    }
    VkImageMemoryBarrier barrier={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=field->image;
    barrier.subresourceRange=(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT,0,levels,0,1};
    barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    VkCommandBuffer cb=begin_oneshot();
    p_vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&barrier);
    p_vkCmdCopyBufferToImage(cb,staging,field->image,barrier.newLayout,levels,copy);
    barrier.oldLayout=barrier.newLayout;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    p_vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,NULL,0,NULL,1,&barrier);
    end_oneshot(cb);
    defer_staging(staging,memory);
    VkDescriptorBufferInfo uniform={s_weather.buffer,0,sizeof(VkAtmosphere)};
    VkDescriptorImageInfo image={s_weather.sampler,field->view,barrier.newLayout};
    VkWriteDescriptorSet writes[]={
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,NULL,set,0,0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,NULL,&uniform,NULL},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,NULL,set,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&image,NULL,NULL}};
    p_vkUpdateDescriptorSets(s_dev,2,writes,0,NULL);
    field->set=set;
    return 1;
}

static void weather_capture(int surface,int top,int height) {
    if ((unsigned)surface>=VK_WIDE_GAME_SURF || height!=240) return;
    VkAtmosphere *data=&s_weather.current[surface][top>=height];
    *data=(VkAtmosphere){0};
    if (!psx_game_enhanced_skyboxes()) return;
    int yaw=0,cx=-1,cy=-1;
    uint32_t tick=0;
    int level=psx_game_sky_atmosphere_view(top,&yaw,&tick,&cx,&cy);
    int32_t eye[4];
    const int deck=(level==0 || level==4) && psx_game_jupiter_deck_view(top,eye,&yaw,&tick);
    if (deck) level=4;
    const SkyAtmosphereProfile *profile=sky_atmosphere_profile(level);
    const int orbit=profile && profile->medium==SKY_ATMOSPHERE_ORBIT_EARTH;
    if (!weather_upload(orbit)) return;
    const double heading=yaw*(6.28318530718/256.)+atan2(s_view.yaw_sin,s_view.yaw_cos);
    const PsxCameraProjection lens=vk_view_lens();
    *data=(VkAtmosphere){
        .frame={s_wide_w*.5f,top,s_view.horizon,s_scale},
        .focal={lens.focal_x,lens.focal_y,cos(heading),sin(heading)},
        .lens={s_view.pitch_sin,s_view.pitch_cos,lens.compression,1},
        .palette={cx,cy,0,0}};
    if (!profile) return;
    if (deck) {
        for (int i=0;i<3;++i) {
            data->deck[i]=(float)eye[i];
            data->clear[i]=((s_surface_clear[surface]>>(5*i))&31)/31.f;
        }
        data->deck[3]=data->clear[3]=1;
    }
    const float phase=orbit?sky_orbit_phase(tick,tick,1):profile->medium==SKY_ATMOSPHERE_DREAM_STORM?
        sky_dream_phase(tick,tick,1):sky_atmosphere_phase(tick,tick,1);
    data->motion[0]=phase; data->motion[1]=(float)level;
    data->motion[2]=profile->lower_scale;data->motion[3]=profile->upper_scale;
    data->palette[2]=profile->blend_from;data->palette[3]=profile->blend_to;
    memcpy(data->horizon,profile->horizon,3*sizeof(float));data->horizon[3]=profile->lower_cover;
    memcpy(data->zenith,profile->zenith,3*sizeof(float));data->zenith[3]=profile->upper_cover;
    memcpy(data->dark,profile->dark,3*sizeof(float));data->dark[3]=(float)profile->celestial;
    memcpy(data->lit,profile->lit,3*sizeof(float));data->lit[3]=(float)profile->silhouette;
    psx_vk_sky_light(level,data->light);
    data->light[1]=-data->light[1];
    if (!profile->celestial) data->light[3]=0;
    data->haze[0]=profile->haze_low;data->haze[1]=profile->haze_high;
    data->haze[2]=profile->haze_rows;data->haze[3]=(float)profile->medium;
}

static int weather_bind(VkCommandBuffer cb,VkPipelineLayout layout,int binding,int surface,int top) {
    if (!s_between_drawing && (unsigned)surface>=VK_WIDE_GAME_SURF) return 0;
    VkAtmosphere *data=s_between_drawing?&s_weather.replay:&s_weather.current[surface][top>=240];
    const int orbit=data->haze[3]==SKY_ATMOSPHERE_ORBIT_EARTH;
    VkDescriptorSet set=s_weather.fields[orbit].set;
    if (!set || !(data->focal[0]>0 && data->focal[1]>0)) return 0;
    const uint32_t slot=s_between_drawing?VK_WORK_PAGES+s_frame_idx%VK_FRAMES:s_work_index;
    uint32_t *used=s_between_drawing?&s_weather.replay_used:&s_work->weather_used;
    for (uint32_t i=0;i<=*used;++i) {
        if (i==VK_WEATHER_SLOTS) return 0;
        const uint32_t offset=(slot*VK_WEATHER_SLOTS+i)*s_weather.stride;
        unsigned char *dest=s_weather.map+offset;
        if (i==*used) {memcpy(dest,data,sizeof *data);++*used;}
        else if (memcmp(dest,data,sizeof *data)) continue;
        p_vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,binding,1,&set,1,&offset);
        return 1;
    }
    return 0;
}
