static void pipeline_cache_begin(void) {
    const VkPipelineCacheCreateInfo info = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    VkPipelineCache cache = VK_NULL_HANDLE;
    VkResult result = p_vkCreatePipelineCache(s_dev, &info, NULL, &cache);
    if (result == VK_SUCCESS)
        s_driver_pipeline_cache = cache;
    else if (result == VK_ERROR_DEVICE_LOST)
        vk_require(result, "pipeline cache creation");
}

static VkPipeline get_pipeline_for_profile(int prog, int topo, int blend, int stencil, int cmask, int depth, int multi,
                                           int warming);

#ifdef PSX_SDL3
#ifdef _WIN32
#include <windows.h>
#undef near
#undef far
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

enum { VK_WARM_FILE = 0x57314b56, VK_WARM_SCHEMA = 1, VK_WARM_MAX = 64, VK_WARM_STARTUP_MAX = 24 };
typedef struct {
    uint32_t magic, version, identity_lo, identity_hi, count, checksum;
    uint32_t recipes[VK_WARM_MAX];
} VkWarmFile;

typedef struct {
    int prog, topo, blend, stencil, cmask, depth;
} VkWarmRecipe;
static char s_pipeline_cache_directory[1024];
static VkWarmFile s_warm;
static unsigned s_warm_seen, s_warm_dirty, s_warm_next;

void vk_renderer_set_pipeline_cache_directory(const char *directory) {
    vkrt_barrier();
    if (s_dev) return;
    s_pipeline_cache_directory[0] = '\0';
    if (!directory || strlen(directory) >= sizeof s_pipeline_cache_directory) return;
#ifdef _WIN32
    /* Only local absolute drive paths. The caller supplies its portable or installed directory. */
    if (!((directory[0] >= 'A' && directory[0] <= 'Z') || (directory[0] >= 'a' && directory[0] <= 'z')) ||
        directory[1] != ':' || (directory[2] != '/' && directory[2] != '\\'))
        return;
#else
    if (directory[0] != '/' || directory[1] == '/') return;
#endif
    memcpy(s_pipeline_cache_directory, directory, strlen(directory) + 1);
}

/* A corrupted journal can select only these existing, single-sample built-in pipeline families. */
static int warm_recipe_decode(uint32_t id, VkWarmRecipe *out) {
    if (id >= 2 * PIPE_CACHE_N) return 0;
    VkWarmRecipe r = {.depth = id >= PIPE_CACHE_N};
    id %= PIPE_CACHE_N;
    r.cmask = id % PIPE_CMASKS;
    id /= PIPE_CMASKS;
    r.stencil = id % PIPE_STENCILS;
    id /= PIPE_STENCILS;
    r.blend = id % PIPE_BLENDS;
    id /= PIPE_BLENDS;
    r.topo = id % PIPE_TOPOS;
    id /= PIPE_TOPOS;
    r.prog = id;
    const int program = r.prog % PIPE_NEAREST;
    if (r.topo || (!program && r.prog >= PIPE_NEAREST) || (program == 2 && r.prog >= PIPE_NEAREST)) return 0;
    if (r.stencil >= VK_RESTORE_PRIOR_STENCIL) {
        if (!r.depth || r.blend) return 0;
        if (r.stencil == VK_RESTORE_PRIOR_STENCIL && ((program != 0 && program != 8) || !r.cmask)) return 0;
        if (r.stencil == VK_COVERED_PRIOR_STENCIL && ((program != 0 && program != 8) || r.cmask)) return 0;
        if (r.stencil == VK_PRIOR_COLOR_STENCIL && ((program != 0 && program != 1) || r.cmask)) return 0;
    } else {
        switch (program) {
        case 0:
        case 1:
        case 6:
        case 7:
            if (r.cmask && r.blend) return 0;
            break;
        case 2:
        case 9:
            if (r.blend || r.cmask) return 0;
            break;
        case 8:
            if (r.blend || !r.cmask || r.stencil > 1) return 0;
            break;
        default:
            return 0;
        }
    }
    *out = r;
    return 1;
}

static uint64_t warm_identity(void) {
    VkPhysicalDeviceProperties properties;
    p_vkGetPhysicalDeviceProperties(s_phys, &properties);
    const uint32_t device[] = {properties.vendorID, properties.deviceID, properties.driverVersion,
                               properties.apiVersion, s_ds_format};
    uint64_t value = gpu_temporal_material_hash(UINT64_C(14695981039346656037), device, sizeof device);
    value = gpu_temporal_material_hash(value, properties.pipelineCacheUUID, VK_UUID_SIZE);
    value = gpu_temporal_material_hash(value, spv_geo_vert, spv_geo_vert_size);
    value = gpu_temporal_material_hash(value, spv_geo_frag, spv_geo_frag_size);
    value = gpu_temporal_material_hash(value, spv_geo_tex_vert, spv_geo_tex_vert_size);
    value = gpu_temporal_material_hash(value, spv_geo_tex_frag, spv_geo_tex_frag_size);
    value = gpu_temporal_material_hash(value, spv_sprite_depth_frag, spv_sprite_depth_frag_size);
    return value;
}

static uint32_t warm_checksum(const VkWarmFile *file) {
    return (uint32_t)gpu_temporal_material_hash(UINT64_C(14695981039346656037), file->recipes,
                                                file->count * sizeof file->recipes[0]);
}

static void warm_path(char path[1056]) {
    snprintf(path, 1056, "%s/vulkan-pipeline-recipes.bin", s_pipeline_cache_directory);
}

static size_t warm_read(const char *path, void *data, size_t limit) {
#ifdef _WIN32
    wchar_t wide[1056];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, sizeof wide / sizeof wide[0])) return 0;
    HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD read = 0;
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || info.nFileSizeHigh ||
        info.nFileSizeLow > limit || !ReadFile(file, data, info.nFileSizeLow, &read, NULL))
        read = 0;
    CloseHandle(file);
    return read;
#else
#ifdef O_NOFOLLOW
    const int file = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (file < 0) return 0;
    struct stat info;
    ssize_t size = 0;
    if (fstat(file, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 && (uint64_t)info.st_size <= limit)
        size = read(file, data, (size_t)info.st_size);
    close(file);
    return size > 0 ? (size_t)size : 0;
#else
    (void)path;
    (void)data;
    (void)limit;
    return 0;
#endif
#endif
}

static void warm_remember(int depth, int key) {
    if (!s_warm_seen) return;
    const uint32_t id = depth * PIPE_CACHE_N + key;
    VkWarmRecipe recipe;
    if (!warm_recipe_decode(id, &recipe)) return;
    for (uint32_t i = 0; i < s_warm.count; ++i)
        if (s_warm.recipes[i] == id) return;
    const unsigned slot = s_warm.count < VK_WARM_MAX ? s_warm.count++ : s_warm_next++ % VK_WARM_MAX;
    s_warm.recipes[slot] = id;
    s_warm_dirty = 1;
}

static void warm_begin(void) {
    if (!s_pipeline_cache_directory[0]) return;
    const uint64_t identity = warm_identity();
    s_warm = (VkWarmFile){.magic = VK_WARM_FILE,
                          .version = VK_WARM_SCHEMA,
                          .identity_lo = (uint32_t)identity,
                          .identity_hi = (uint32_t)(identity >> 32)};
    s_warm_seen = 1;
    char path[1056];
    warm_path(path);
    VkWarmFile previous = {0};
    const size_t bytes = warm_read(path, &previous, sizeof previous);
    if (previous.magic != s_warm.magic || previous.version != s_warm.version ||
        previous.identity_lo != s_warm.identity_lo || previous.identity_hi != s_warm.identity_hi ||
        previous.count > VK_WARM_MAX || bytes != offsetof(VkWarmFile, recipes) + previous.count * sizeof(uint32_t) ||
        previous.checksum != warm_checksum(&previous))
        return;
    for (unsigned i = 0; i < previous.count; ++i) {
        VkWarmRecipe recipe;
        if (!warm_recipe_decode(previous.recipes[i], &recipe)) return;
        for (unsigned j = 0; j < i; ++j)
            if (previous.recipes[j] == previous.recipes[i]) return;
    }
    s_warm = previous;
    const uint64_t frequency = SDL_GetPerformanceFrequency(), start = SDL_GetPerformanceCounter();
    const uint64_t limit = frequency / 10;
    unsigned warmed = 0;
    for (unsigned i = 0; i < previous.count && i < VK_WARM_STARTUP_MAX && SDL_GetPerformanceCounter() - start < limit;
         ++i) {
        VkWarmRecipe r;
        if (!warm_recipe_decode(previous.recipes[i], &r)) break;
        if (get_pipeline_for_profile(r.prog, r.topo, r.blend, r.stencil, r.cmask, r.depth, 0, 1)) ++warmed;
    }
    fprintf(stdout, "psxrecomp: Vulkan graphics pipelines warmed %u/%u in %.2f ms\n", warmed, previous.count,
            frequency ? 1000.0 * (SDL_GetPerformanceCounter() - start) / (double)frequency : 0.0);
}

static void warm_finish(void) {
    if (!s_warm_seen || !s_warm_dirty) goto done;
    if (!SDL_CreateDirectory(s_pipeline_cache_directory)) goto done;
    char path[1056], temporary[1112];
    warm_path(path);
    const uint64_t stamp = SDL_GetPerformanceCounter();
    SDL_IOStream *output = NULL;
    for (unsigned i = 0; i < 8 && !output; ++i) {
        snprintf(temporary, sizeof temporary, "%s.tmp.%llu.%u", path, (unsigned long long)stamp, i);
        output = SDL_IOFromFile(temporary, "wbx");
    }
    if (output) {
        s_warm.checksum = warm_checksum(&s_warm);
        const size_t bytes = offsetof(VkWarmFile, recipes) + s_warm.count * sizeof(uint32_t);
        const int written = SDL_WriteIO(output, &s_warm, bytes) == bytes;
        const int closed = SDL_CloseIO(output);
        if (!written || !closed || !SDL_RenamePath(temporary, path)) SDL_RemovePath(temporary);
    }
done:
    s_warm_seen = s_warm_dirty = s_warm_next = 0;
    s_warm = (VkWarmFile){0};
}
#else
void vk_renderer_set_pipeline_cache_directory(const char *directory) {
    vkrt_barrier();
    (void)directory;
}
static void warm_remember(int depth, int key) {
    (void)depth;
    (void)key;
}
static void warm_begin(void) {}
static void warm_finish(void) {}
#endif

static void pipeline_cache_end(void) {
    warm_finish();
    if (s_driver_pipeline_cache) p_vkDestroyPipelineCache(s_dev, s_driver_pipeline_cache, NULL);
    s_driver_pipeline_cache = VK_NULL_HANDLE;
}
