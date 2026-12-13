static PFN_vkReleaseSwapchainImagesEXT s_release_images;
static uint32_t s_late_image = UINT32_MAX;

/* Consume the unused presentation signal. The recorded layout transitions must still reach the GPU. */
static void release_late_image(uint32_t image) {
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkSubmitInfo drain = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    drain.waitSemaphoreCount = 1;
    drain.pWaitSemaphores = &s_sem_present[image];
    drain.pWaitDstStageMask = &stage;
    vk_require(p_vkQueueSubmit(s_queue,1,&drain,s_present_done[image]),"late frame semaphore");
    s_late_image = image;
}

static int release_retire(int wait) {
    if (s_late_image == UINT32_MAX) return 1;
    VkFence fence = s_present_done[s_late_image];
    if (!wait && p_vkGetFenceStatus(s_dev,fence) == VK_NOT_READY) return 0;
    vk_require(p_vkWaitForFences(s_dev,1,&fence,VK_TRUE,UINT64_MAX),"late frame completion");
    VkReleaseSwapchainImagesInfoEXT release = {VK_STRUCTURE_TYPE_RELEASE_SWAPCHAIN_IMAGES_INFO_EXT};
    release.swapchain = s_swapchain;
    release.imageIndexCount = 1;
    release.pImageIndices = &s_late_image;
    vk_require(s_release_images(s_dev,&release),"late image release");
    s_late_image = UINT32_MAX;
    return 1;
}

/* Only the worker touches the queue until present_retire returns ownership to the render thread. */
static struct {
    SDL_Thread *thread;
    SDL_mutex *mutex;
    SDL_cond *changed;
    int stop, busy, pending, unavailable;
    uint32_t image;
    uint64_t deadline, capture, epoch, target, color;
    int extra;
    VkResult result;
    uint32_t elapsed;
} s_presenter;

static int present_worker(void *arg) {
    (void)arg;
    SDL_LockMutex(s_presenter.mutex);
    for (;;) {
        while (!s_presenter.busy && !s_presenter.stop)
            SDL_CondWait(s_presenter.changed,s_presenter.mutex);
        if (s_presenter.stop) break;
        const uint32_t image = s_presenter.image;
        SDL_UnlockMutex(s_presenter.mutex);
        VkSwapchainPresentFenceInfoEXT fence = {VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT};
        fence.swapchainCount = 1;
        fence.pFences = &s_present_done[image];
        VkPresentInfoKHR info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.pNext = &fence;
        info.waitSemaphoreCount = info.swapchainCount = 1;
        info.pWaitSemaphores = &s_sem_present[image];
        info.pSwapchains = &s_swapchain;
        info.pImageIndices = &image;
#ifdef PSX_SDL3
        const uint64_t now = SDL_GetPerformanceCounter();
        if (s_presenter.target > now) {
            const uint64_t frequency = SDL_GetPerformanceFrequency();
            const uint64_t left = SDL_min(s_presenter.target - now, frequency / 100);
            SDL_DelayPrecise((uint64_t)(1e9 * left / frequency));
        }
#endif
        const uint64_t start = SDL_GetPerformanceCounter();
        const VkResult result = s_presenter.deadline && start >= s_presenter.deadline
            ? VK_NOT_READY : p_vkQueuePresentKHR(s_queue,&info);
        const uint32_t elapsed = perf_elapsed_us(start);
        if (result != VK_NOT_READY)
            psx_video_telemetry_present(result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR);
        SDL_LockMutex(s_presenter.mutex);
        s_presenter.result = result;
        s_presenter.elapsed = elapsed;
        s_presenter.busy = 0;
        SDL_CondBroadcast(s_presenter.changed);
    }
    SDL_UnlockMutex(s_presenter.mutex);
    return 0;
}

static int present_retire(int wait) {
    if (!s_presenter.pending) return 1;
    SDL_LockMutex(s_presenter.mutex);
    while (wait && s_presenter.busy) SDL_CondWait(s_presenter.changed,s_presenter.mutex);
    const int done = !s_presenter.busy;
    SDL_UnlockMutex(s_presenter.mutex);
    if (!done) return 0;
    const VkResult result = s_presenter.result;
    s_presenter.pending = 0;
    if (result == VK_NOT_READY) {
        release_late_image(s_presenter.image);
        if (s_presenter.extra) ++s_skipped_extra;
        return 1;
    }
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
        present_accepted(s_presenter.capture,s_presenter.epoch,s_presenter.extra,s_presenter.color);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
        s_present_pending[s_presenter.image] = 1;
    s_perf_cur.present_us += s_presenter.elapsed;
    if (result == VK_ERROR_OUT_OF_DATE_KHR) s_swapchain_stale = 1;
    else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) vk_failed("queue presentation",result);
    return 1;
}

static void present_stop(void) {
    present_retire(1);
    if (s_presenter.thread) {
        SDL_LockMutex(s_presenter.mutex);
        s_presenter.stop = 1;
        SDL_CondBroadcast(s_presenter.changed);
        SDL_UnlockMutex(s_presenter.mutex);
        SDL_WaitThread(s_presenter.thread,NULL);
    }
    if (s_presenter.changed) SDL_DestroyCond(s_presenter.changed);
    if (s_presenter.mutex) SDL_DestroyMutex(s_presenter.mutex);
    memset(&s_presenter,0,sizeof s_presenter);
}

static int present_defer(uint32_t image) {
    if (s_presenter.unavailable || s_presenter.pending) return 0;
    if (!s_presenter.thread) {
        s_presenter.mutex = SDL_CreateMutex();
        s_presenter.changed = SDL_CreateCond();
        if (s_presenter.mutex && s_presenter.changed)
            s_presenter.thread = SDL_CreateThread(present_worker,"psx-vk-present",NULL);
        if (!s_presenter.thread) {
            present_stop();
            s_presenter.unavailable = 1;
            return 0;
        }
    }
    SDL_LockMutex(s_presenter.mutex);
    s_presenter.image = image;
    s_presenter.extra = s_between_drawing;
    s_presenter.target = s_native_present ? s_native_target : s_native_target && s_extra_wait ? s_extra_target : 0;
    s_presenter.capture = s_native_present ? s_base_count : 0;
    s_presenter.epoch = s_cadence_epoch;
    s_presenter.color = s_color_submitting;
    s_presenter.deadline = s_extra_wait ? s_extra_deadline : 0;
    s_presenter.busy = s_presenter.pending = 1;
    SDL_CondBroadcast(s_presenter.changed);
    SDL_UnlockMutex(s_presenter.mutex);
    return 1;
}
