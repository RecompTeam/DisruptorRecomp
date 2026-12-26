/* Development capture reads only requested, swapchain images accepted by vkQueuePresentKHR. */
typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *pixels;
} VkCaptureReadback;

static int s_snapshot_capable;
int vk_renderer_snapshot_supported(void) {
    vkrt_barrier();
    return s_ctx_ok && s_swapchain && s_snapshot_capable; }
#ifdef PSX_VK_SHOWN_CAPTURE
static char s_capture_folder[512];
static int s_capture_width, s_capture_index;
static int s_capture_gaps[2000];

static void vk_capture_configure(void) {
    const char *folder = getenv("PSX_GL_SHOWN_DUMP");
    s_capture_left = s_capture_index = 0;
    s_capture_accepted = 0;
    if (!folder || !*folder || strlen(folder) >= sizeof s_capture_folder) return;
    const char *count = getenv("PSX_GL_SHOWN_DUMP_COUNT"), *width = getenv("PSX_GL_SHOWN_DUMP_WIDTH");
    const char *skip = getenv("PSX_GL_SHOWN_DUMP_SKIP");
    s_capture_width = width ? atoi(width) : 640;
    const int frames = count ? atoi(count) : 240;
    if (s_capture_width < 1 || s_capture_width > 3840 || frames < 1 || frames > 2000) return;
    snprintf(s_capture_folder, sizeof s_capture_folder, "%s", folder);
    s_capture_skip = skip ? atoi(skip) : 0;
    if (!psx_shown_schedule(s_capture_gaps,getenv("PSX_GL_SHOWN_DUMP_INDICES"),s_capture_skip,frames)) return;
    s_capture_left = frames;
}

#endif
static VkImageUsageFlags vk_capture_usage(VkImageUsageFlags supported,VkFormat format) {
    s_snapshot_capable=(supported&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)!=0 && vk_surface_color_rank(format)<8;
#ifdef PSX_VK_SHOWN_CAPTURE
    if(!s_snapshot_capable && s_capture_left){vk_log("shown capture unavailable for this swapchain");s_capture_left=0;}
#endif
    return s_snapshot_capable?VK_IMAGE_USAGE_TRANSFER_SRC_BIT:0;
}

static void vk_capture_record(VkCaptureReadback *readback, VkCommandBuffer cb, VkImage image) {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *pixels;
    if (!make_staging((VkDeviceSize)s_sc_extent.width * s_sc_extent.height * 4, &buffer, &memory, &pixels)) {
        vk_log("shown capture staging allocation failed");
        return;
    }
    *readback = (VkCaptureReadback){buffer, memory, pixels};
    img_barrier(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageOffset.y = hidden_rows();
    copy.imageExtent = (VkExtent3D){s_sc_extent.width, s_sc_extent.height - copy.imageOffset.y, 1};
    p_vkCmdCopyImageToBuffer(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    readback_to_host(cb, buffer);
}

/* Both SDL paths resample in the swapchain's byte format before dropping alpha. */
static uint8_t *vk_capture_rgb(const void *pixels,int w,int h,VkFormat screen,int requested,int *width,int *height) {
    const int out_w=SDL_min(w,requested),out_h=SDL_max(1,(int)((int64_t)out_w*h/w));
    const int bgra=screen==VK_FORMAT_B8G8R8A8_UNORM || screen==VK_FORMAT_B8G8R8A8_SRGB;
    SDL_Surface *source, *scaled;
#if defined(PSX_SDL3)
    const SDL_PixelFormat format = bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
    source = SDL_CreateSurfaceFrom(w, h, format, (void *)pixels, w * 4);
    scaled = SDL_CreateSurface(out_w, out_h, format);
    int ok = source && scaled && SDL_StretchSurface(source, NULL, scaled, NULL, SDL_SCALEMODE_LINEAR);
#else
    const Uint32 format = bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
    source = SDL_CreateRGBSurfaceWithFormatFrom((void *)pixels, w, h, 32, w * 4, format);
    scaled = SDL_CreateRGBSurfaceWithFormat(0, out_w, out_h, 32, format);
    int ok = source && scaled && SDL_SoftStretchLinear(source, NULL, scaled, NULL) == 0;
#endif
    uint8_t *rgb=ok?malloc((size_t)out_w*out_h*3):NULL;
    for(int y=0;rgb && y<out_h;++y){
        const uint8_t *src=(const uint8_t *)scaled->pixels+(size_t)y*scaled->pitch;
        uint8_t *dst=rgb+(size_t)y*out_w*3;
        for(int x=0;x<out_w;++x){
            dst[3*x]=src[4*x+(bgra?2:0)];dst[3*x+1]=src[4*x+1];dst[3*x+2]=src[4*x+(bgra?0:2)];
        }
    }
#if defined(PSX_SDL3)
    SDL_DestroySurface(scaled);
    SDL_DestroySurface(source);
#else
    SDL_FreeSurface(scaled);
    SDL_FreeSurface(source);
#endif
    *width=out_w;*height=out_h;return rgb;
}
#ifdef PSX_VK_SHOWN_CAPTURE
static int vk_capture_write(const void *pixels) {
    int w,h;
    uint8_t *rgb=vk_capture_rgb(pixels,(int)s_sc_extent.width,(int)s_sc_extent.height-hidden_rows(),s_sc_format,s_capture_width,&w,&h);
    if(!rgb)return 0;
    char path[544];snprintf(path,sizeof path,"%s/shown_%04d.ppm",s_capture_folder,s_capture_index);
    FILE *f=fopen(path,"wb");
    int ok=f && fprintf(f,"P6\n%d %d\n255\n",w,h)>0 && fwrite(rgb,3,(size_t)w*h,f)==(size_t)w*h;
    if(f && fclose(f)!=0)ok=0;
    free(rgb);return ok;
}
#endif

static struct {
    VkCaptureReadback read;
    VkFence fence;
    int w,h,width,sequence;
    VkFormat format;
} s_snapshot;
void vk_renderer_snapshot_poll(void) {
    vkrt_barrier();
    if(!s_snapshot.read.buffer || p_vkGetFenceStatus(s_dev,s_snapshot.fence)!=VK_SUCCESS)return;
    int w=0,h=0;
    uint8_t *rgb=vk_capture_rgb(s_snapshot.read.pixels,s_snapshot.w,s_snapshot.h,s_snapshot.format,s_snapshot.width,&w,&h);
    gpu_shown_snapshot_store(rgb,w,h,s_snapshot.sequence);
    free_staging(s_snapshot.read.buffer,s_snapshot.read.memory);
    memset(&s_snapshot,0,sizeof s_snapshot);
}
