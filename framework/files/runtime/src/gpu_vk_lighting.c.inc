/* Native device operations used by the shared probe-lighting graph. Each upload and uniform range lives until its
 * submission fence. */
#include "gpu_vk_light_graph.h"
typedef struct {
    const char *name;
    int offset, binding, count, kind;
} VkLightUniform;
typedef struct {
    const char *name;
    const uint32_t *vert;
    size_t vert_bytes;
    const uint32_t *frag;
    size_t frag_bytes;
    const VkLightUniform *uniforms;
    int fields, bytes, samplers;
    uint32_t active;
} VkLightProgramInfo;
#include "vk_light_spv.h"

enum {
    FX_IMAGES = 192,
    FX_FBOS = 64,
    FX_PROGRAMS = 32,
    FX_PASSES = 32,
    FX_PIPELINES = 128,
    FX_UNITS = 32,
    FX_COLOR = 0x8ce0,
    FX_DS = 0x821a,
    FX_TEX2D = 0x0de1,
    FX_TEXMS = 0x9100,
    FX_BLEND = 0x0be2,
    FX_DEPTH = 0x0b71,
    FX_SCISSOR = 0x0c11,
    FX_STENCIL = 0x0b90,
    FX_CULL = 0x0b44
};
typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view, attachment;
    VkFormat format;
    VkImageLayout layout;
    VkImageLayout *shared_layout;
    VkImageAspectFlags aspect;
    int width, height, used, linear, external;
} FxImage;
typedef struct {
    int used, n, pass, w, h;
    unsigned color[3], depth;
    VkFramebuffer fb;
} FxFbo;
typedef struct {
    int n;
    VkFormat color[3], depth;
    VkRenderPass pass;
} FxPass;
typedef struct {
    unsigned kind;
    int samplers[32];
    unsigned char *data;
} FxProgram;
typedef struct {
    VkShaderModule vert, frag;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
} FxModule;
typedef struct {
    int program, pass, format, blend, depth, write, mask;
    unsigned blend_func[4];
    VkPipeline pipeline;
} FxPipeline;
typedef struct FxUpload {
    struct FxUpload *next;
    VkBuffer buffer;
    VkDeviceMemory memory;
    unsigned char *map;
    size_t bytes, used;
} FxUpload;
typedef struct FxDescriptors {
    struct FxDescriptors *next;
    VkDescriptorPool pool;
    int used;
} FxDescriptors;
typedef struct {
    FxImage image;
    VkFramebuffer framebuffer;
} FxRetired;
typedef struct {
    FxUpload *uploads;
    FxDescriptors *descriptors, *current;
    GpuTemporalBuffer garbage;
    unsigned garbage_count;
    VkDeviceSize alignment;
    uint64_t generation;
} FxFlight;
typedef struct {
    unsigned program, draw, read, active, bound[FX_UNITS][2];
    int viewport[4], scissor[4];
    int blend, depth, scissor_on, stencil, cull, depth_write, color_mask;
    unsigned depth_func, blend_func[4];
    float clear[4], depth_clear;
} FxState;
static struct {
    FxImage images[FX_IMAGES];
    FxFbo fbos[FX_FBOS];
    FxProgram programs[FX_PROGRAMS];
    FxModule modules[VK_LIGHT_FLAT+1];
    FxPipeline pipelines[FX_PIPELINES];
    int pipeline_count;
    FxPass passes[FX_PASSES];
    int pass_count;
    FxState state;
    FxFlight flight[VK_FRAMES], *slot;
    VkCommandBuffer cb;
    uint32_t image_index;
    unsigned dummy, dummy_ms;
    int failed, final_draw, multisamples;
    unsigned depth_copy[VK_FRAMES], depth_fb[VK_FRAMES];
    VkShaderModule depth_module;
    VkPipelineLayout depth_layout;
    VkPipeline depth_pipe;
    uint64_t frames, draws;
    unsigned executed;
} s_fx;
static int fx_problem(const char *operation) {
    if (!s_fx.failed)
        fprintf(stderr, "psxrecomp: vulkan: lighting pass failed: %s\n", operation);
    s_fx.failed = 1;
    return 0;
}
int vk_light_ok(void) {
    return !s_fx.failed;
}
static void fx_destroy_image(FxImage *t) {
    if (!t->external) {
        if (t->attachment && t->view != t->attachment)
            p_vkDestroyImageView(s_dev, t->attachment, NULL);
        if (t->view)
            p_vkDestroyImageView(s_dev, t->view, NULL);
        if (t->image)
            p_vkDestroyImage(s_dev, t->image, NULL);
        if (t->memory)
            p_vkFreeMemory(s_dev, t->memory, NULL);
    }
    *t = (FxImage){0};
}
static void fx_collect(FxFlight *slot) {
    FxRetired *g = slot->garbage.data;
    for (unsigned i = 0; i < slot->garbage_count; ++i)
        if (g[i].framebuffer)
            p_vkDestroyFramebuffer(s_dev, g[i].framebuffer, NULL);
    for (unsigned i = 0; i < slot->garbage_count; ++i)
        fx_destroy_image(&g[i].image);
    slot->garbage_count = 0;
}
static void fx_retire(FxImage *image, VkFramebuffer fb) {
    FxFlight *slot = s_fx.slot;
    FxRetired *list = gpu_temporal_reserve(&slot->garbage, ((size_t)slot->garbage_count + 1) * sizeof(*list));
    if (!list)
        vk_failed("lighting retirement allocation", VK_ERROR_OUT_OF_HOST_MEMORY);
    FxRetired *entry = &list[slot->garbage_count++];
    *entry = (FxRetired){.framebuffer = fb};
    if (image) {
        entry->image = *image;
        *image = (FxImage){0};
    }
}
static void fx_upload_destroy(FxUpload *u) {
    while (u) {
        FxUpload *next = u->next;
        if (u->map)
            p_vkUnmapMemory(s_dev, u->memory);
        if (u->buffer)
            p_vkDestroyBuffer(s_dev, u->buffer, NULL);
        if (u->memory)
            p_vkFreeMemory(s_dev, u->memory, NULL);
        free(u);
        u = next;
    }
}
static FxUpload *fx_upload(size_t size, VkDeviceSize *offset) {
    FxFlight *slot = s_fx.slot;
    for (FxUpload **cursor = &slot->uploads;; cursor = &(*cursor)->next) {
        if (!*cursor) {
            FxUpload *u = calloc(1, sizeof *u);
            if (!u) {
                fx_problem("upload allocation");
                return NULL;
            }
            u->bytes = SDL_max(size, (size_t)262144);
            if (!create_mapped_buffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, u->bytes,
                                      &u->buffer, &u->memory, (void **)&u->map)) {
                free(u);
                fx_problem("upload memory");
                return NULL;
            }
            *cursor = u;
        }
        FxUpload *u = *cursor;
        size_t align = (size_t)slot->alignment, at = (u->used + align - 1) & ~(align - 1);
        if (at <= u->bytes && size <= u->bytes - at) {
            u->used = at + size;
            *offset = at;
            return u;
        }
    }
}
static VkDescriptorSet fx_set(VkDescriptorSetLayout dsl) {
    FxFlight *slot = s_fx.slot;
    FxDescriptors **cursor = &slot->descriptors;
    if (slot->current && slot->current->used >= 64)
        cursor = &slot->current->next;
    else if (slot->current) {
        cursor = NULL;
    }
    FxDescriptors *block = cursor ? *cursor : slot->current;
    if (!block) {
        block = calloc(1, sizeof *block);
        if (!block)
            return VK_NULL_HANDLE;
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64 * 20}};
        VkDescriptorPoolCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = 64;
        info.poolSizeCount = 2;
        info.pPoolSizes = sizes;
        if (p_vkCreateDescriptorPool(s_dev, &info, NULL, &block->pool) != VK_SUCCESS) {
            free(block);
            return VK_NULL_HANDLE;
        }
        *cursor = block;
    }
    slot->current = block;
    VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = block->pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &dsl;
    VkDescriptorSet set;
    if (p_vkAllocateDescriptorSets(s_dev, &alloc, &set) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    ++block->used;
    return set;
}
static void fx_barrier(FxImage *t, VkImageLayout next) {
    VkImageLayout *layout = t->shared_layout ? t->shared_layout : &t->layout;
    const VkImageLayout old = *layout;
    if (t->aspect == VK_IMAGE_ASPECT_COLOR_BIT && old != next) {
        img_to(s_fx.cb, t->image, layout, next);
        return;
    }
    if (old == next &&
        (next == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || next == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL))
        return;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t->image;
    b.subresourceRange = (VkImageSubresourceRange){t->aspect, 0, 1, 0, 1};
    b.oldLayout = old;
    b.newLayout = next;
    VkPipelineStageFlags src, dst;
    layout_access(old, &b.srcAccessMask, &src);
    layout_access(next, &b.dstAccessMask, &dst);
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags ds = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (old == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        src = tests;
        b.srcAccessMask = ds;
    }
    if (next == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        dst = tests;
        b.dstAccessMask = ds;
    }
    if (old == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
        src = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
        b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    if (next == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
        dst = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    p_vkCmdPipelineBarrier(s_fx.cb, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
    *layout = next;
}
static VkFormat fx_format(unsigned format) {
    switch (format) {
    case 0x8814:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 0x881a:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 0x8230:
        return VK_FORMAT_R32G32_SFLOAT;
    case 0x8236:
        return VK_FORMAT_R32_UINT;
    case 0x822e:
        return VK_FORMAT_R32_SFLOAT;
    case 0x8229:
        return VK_FORMAT_R8_UNORM;
    case 0x88f0:
        return s_ds_format;
    default:
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
}
static int fx_image_storage(unsigned id, unsigned format, int w, int h) {
    if (id < VK_LIGHT_SCRATCH_FIRST || id >= FX_IMAGES || w <= 0 || h <= 0)
        return 0;
    FxImage t = {.used = 1,
                 .width = w,
                 .height = h,
                 .format = fx_format(format),
                 .aspect = format == 0x88f0 ? DS_ASPECT : VK_IMAGE_ASPECT_COLOR_BIT};
    const int depth = t.aspect != VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageUsageFlags use =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (!make_image(t.format, w, h, use, t.aspect, &t.image, &t.memory, &t.attachment))
        return 0;
    if (depth) {
        if (!sampled_depth_view(t.image, &t.view)) {
            fx_destroy_image(&t);
            return 0;
        }
    } else
        t.view = t.attachment;
    if (s_fx.images[id].image)
        fx_retire(&s_fx.images[id], VK_NULL_HANDLE);
    s_fx.images[id] = t;
    FxImage *image = &s_fx.images[id];
    fx_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageSubresourceRange range = {t.aspect, 0, 1, 0, 1};
    if (depth) {
        VkClearDepthStencilValue clear = {1.0f, 0};
        p_vkCmdClearDepthStencilImage(s_fx.cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
    } else {
        VkClearColorValue clear = {0};
        p_vkCmdClearColorImage(s_fx.cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
    }
    return 1;
}
void vk_light_names(int fbo, int n, unsigned *ids) {
    for (int k = 0; k < n; ++k) {
        ids[k] = 0;
        if (fbo) {
            for (unsigned i = 1; i < FX_FBOS; ++i)
                if (!s_fx.fbos[i].used) {
                    s_fx.fbos[i] = (FxFbo){.used = 1, .n = 1};
                    ids[k] = i;
                    break;
                }
        } else {
            for (unsigned i = VK_LIGHT_SCRATCH_FIRST; i < FX_IMAGES; ++i)
                if (!s_fx.images[i].used) {
                    s_fx.images[i].used = 1;
                    ids[k] = i;
                    break;
                }
        }
    }
}
unsigned vk_light_image(unsigned format, int w, int h) {
    unsigned id;
    vk_light_names(0, 1, &id);
    if (id && !fx_image_storage(id, format, w, h)) {
        s_fx.images[id] = (FxImage){0};
        return 0;
    }
    if (id)
        s_fx.state.bound[s_fx.state.active][0] = id;
    return id;
}
void vk_light_bind(unsigned target, unsigned id) {
    if (id < FX_IMAGES)
        s_fx.state.bound[s_fx.state.active][target == FX_TEXMS] = id;
}
void vk_light_unit(unsigned unit) {
    if (unit >= 0x84c0 && unit < 0x84c0 + FX_UNITS)
        s_fx.state.active = unit - 0x84c0;
}
void vk_light_filter(unsigned pname, int value) {
    unsigned id = s_fx.state.bound[s_fx.state.active][0];
    if (id && (pname == 0x2800 || pname == 0x2801))
        s_fx.images[id].linear = value == 0x2601;
}
void vk_light_storage(unsigned format, int w, int h) {
    if (!fx_image_storage(s_fx.state.bound[s_fx.state.active][0], format, w, h))
        fx_problem("image storage");
}
static void fx_forget_fb(FxFbo *f) {
    if (f->fb)
        fx_retire(NULL, f->fb);
    f->fb = VK_NULL_HANDLE;
}
void vk_light_delete(int fbo, int n, const unsigned *ids) {
    for (int k = 0; k < n; ++k) {
        unsigned id = ids[k];
        if (fbo) {
            if (id && id < FX_FBOS) {
                fx_forget_fb(&s_fx.fbos[id]);
                s_fx.fbos[id] = (FxFbo){0};
            }
        } else if (id >= VK_LIGHT_SCRATCH_FIRST && id < FX_IMAGES && s_fx.images[id].used) {
            for (int j = 1; j < FX_FBOS; ++j) {
                FxFbo *f = &s_fx.fbos[j];
                int detach = f->depth == id;
                if (detach)
                    f->depth = 0;
                for (int a = 0; a < 3; ++a)
                    if (f->color[a] == id) {
                        f->color[a] = 0;
                        detach = 1;
                    }
                if (detach)
                    fx_forget_fb(f);
            }
            fx_retire(&s_fx.images[id], VK_NULL_HANDLE);
            for (int u = 0; u < FX_UNITS; ++u)
                for (int kind = 0; kind < 2; ++kind)
                    if (s_fx.state.bound[u][kind] == id)
                        s_fx.state.bound[u][kind] = 0;
        }
    }
}
void vk_light_fbo(unsigned target, unsigned id) {
    if (id >= FX_FBOS)
        return;
    if (target != 0x8ca8)
        s_fx.state.draw = id;
    if (target != 0x8ca9)
        s_fx.state.read = id;
}
void vk_light_attach(unsigned a, unsigned id) {
    if (!s_fx.state.draw || id >= FX_IMAGES)
        return;
    FxFbo *f = &s_fx.fbos[s_fx.state.draw];
    unsigned *place = a == FX_DS ? &f->depth : a >= FX_COLOR && a < FX_COLOR + 3 ? &f->color[a - FX_COLOR] : NULL;
    if (place && *place != id) {
        fx_forget_fb(f);
        *place = id;
    }
}
void vk_light_buffers(int n, const unsigned *attachments) {
    if (!s_fx.state.draw)
        return;
    FxFbo *f = &s_fx.fbos[s_fx.state.draw];
    if (n < 0 || n > 3) {
        fx_problem("color attachment count");
        return;
    }
    for (int i = 0; i < n; ++i)
        if (attachments[i] != FX_COLOR + i) {
            fx_problem("color attachment order");
            return;
        }
    if (f->n != n) {
        fx_forget_fb(f);
        f->n = n;
    }
}
static int fx_pass(int n, const VkFormat formats[3], VkFormat depth) {
    for (int i = 0; i < s_fx.pass_count; ++i) {
        FxPass *p = &s_fx.passes[i];
        if (p->n == n && p->depth == depth && !memcmp(p->color, formats, (size_t)n * sizeof *formats))
            return i + 1;
    }
    if (s_fx.pass_count == FX_PASSES)
        return 0;
    VkAttachmentDescription a[4] = {0};
    VkAttachmentReference color[3], ds = {0};
    for (int i = 0; i < n + (depth != VK_FORMAT_UNDEFINED); ++i) {
        int d = i == n;
        a[i].format = d ? depth : formats[i];
        a[i].samples = VK_SAMPLE_COUNT_1_BIT;
        a[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a[i].initialLayout = a[i].finalLayout =
            d ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref = {(uint32_t)i, a[i].initialLayout};
        if (d)
            ds = ref;
        else
            color[i] = ref;
    }
    VkSubpassDescription sub = {0};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = (uint32_t)n;
    sub.pColorAttachments = n ? color : NULL;
    if (depth != VK_FORMAT_UNDEFINED)
        sub.pDepthStencilAttachment = &ds;
    VkRenderPassCreateInfo info = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = (uint32_t)(n + (depth != VK_FORMAT_UNDEFINED));
    info.pAttachments = a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    VkRenderPass made;
    if (p_vkCreateRenderPass(s_dev, &info, NULL, &made) != VK_SUCCESS)
        return 0;
    FxPass *p = &s_fx.passes[s_fx.pass_count++];
    p->n = n;
    p->depth = depth;
    memcpy(p->color, formats, (size_t)n * sizeof *formats);
    p->pass = made;
    return s_fx.pass_count;
}
int vk_light_complete(void) {
    if (!s_fx.state.draw)
        return 1;
    FxFbo *f = &s_fx.fbos[s_fx.state.draw];
    if (f->fb)
        return 1;
    VkImageView views[4];
    VkFormat formats[3] = {0}, depth = VK_FORMAT_UNDEFINED;
    int total = f->n + (f->depth != 0);
    if (!total || !f->used)
        return 0;
    for (int i = 0; i < total; ++i) {
        unsigned id = i < f->n ? f->color[i] : f->depth;
        if (!id || id >= FX_IMAGES)
            return 0;
        FxImage *t = &s_fx.images[id];
        if (!t->attachment)
            return 0;
        if (!i) {
            f->w = t->width;
            f->h = t->height;
        } else if (f->w != t->width || f->h != t->height)
            return 0;
        views[i] = t->attachment;
        if (i < f->n)
            formats[i] = t->format;
        else
            depth = t->format;
    }
    f->pass = fx_pass(f->n, formats, depth);
    if (!f->pass)
        return 0;
    VkFramebufferCreateInfo info = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = s_fx.passes[f->pass - 1].pass;
    info.attachmentCount = (uint32_t)total;
    info.pAttachments = views;
    info.width = (uint32_t)f->w;
    info.height = (uint32_t)f->h;
    info.layers = 1;
    VkFramebuffer made;
    if (p_vkCreateFramebuffer(s_dev, &info, NULL, &made) != VK_SUCCESS)
        return 0;
    f->fb = made;
    return 1;
}
int vk_light_target(unsigned *id, unsigned color, unsigned depth) {
    vk_light_names(1, 1, id);
    if (!*id)
        return 0;
    vk_light_fbo(0x8d40, *id);
    FxFbo *f = &s_fx.fbos[*id];
    f->n = color ? 1 : 0;
    f->color[0] = color;
    f->depth = depth;
    return vk_light_complete();
}
void vk_light_upload(int x, int y, int w, int h, unsigned format, unsigned type, const void *pixels) {
    unsigned id = s_fx.state.bound[s_fx.state.active][0];
    if (!id || !pixels || w <= 0 || h <= 0)
        return;
    FxImage *t = &s_fx.images[id];
    if (x < 0 || y < 0 || x > t->width - w || y > t->height - h) {
        fx_problem("texture upload rectangle");
        return;
    }
    const size_t bytes = (size_t)w * h * (type == 0x1401 ? 1 : 4) * (format == 0x1908 ? 4 : format == 0x8227 ? 2 : 1);
    VkDeviceSize offset;
    FxUpload *data = fx_upload(bytes, &offset);
    if (!data)
        return;
    memcpy(data->map + offset, pixels, bytes);
    fx_barrier(t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.bufferOffset = offset;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageOffset = (VkOffset3D){x, y, 0};
    copy.imageExtent = (VkExtent3D){(uint32_t)w, (uint32_t)h, 1};
    p_vkCmdCopyBufferToImage(s_fx.cb, data->buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

static int fx_module(unsigned kind) {
    if (!kind || kind > sizeof fx_programs / sizeof *fx_programs)
        return 0;
    FxModule *m = &s_fx.modules[kind];
    if (m->layout)
        return 1;
    const VkLightProgramInfo *p = &fx_programs[kind - 1];
    if (!m->vert)
        m->vert = make_module(p->vert, (uint32_t)p->vert_bytes);
    if (!m->frag)
        m->frag = make_module(p->frag, (uint32_t)p->frag_bytes);
    if (!m->vert || !m->frag)
        return 0;
    if (!m->dsl) {
        VkDescriptorSetLayoutBinding bindings[32] = {0};
        unsigned n = 1;
        bindings[0] = (VkDescriptorSetLayoutBinding){0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        for (int i = 0; i < p->fields; ++i) {
            const VkLightUniform *u = &p->uniforms[i];
            if (!u->kind || !(p->active & (1u << u->binding)))
                continue;
            if (n >= 32)
                return 0;
            bindings[n++] =
                (VkDescriptorSetLayoutBinding){(uint32_t)u->binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        }
        VkDescriptorSetLayoutCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = n;
        info.pBindings = bindings;
        VkDescriptorSetLayout dsl;
        if (p_vkCreateDescriptorSetLayout(s_dev, &info, NULL, &dsl) != VK_SUCCESS)
            return 0;
        m->dsl = dsl;
    }
    VkPipelineLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &m->dsl;
    VkPipelineLayout made;
    if (p_vkCreatePipelineLayout(s_dev, &layout, NULL, &made) != VK_SUCCESS)
        return 0;
    m->layout = made;
    return 1;
}
unsigned vk_light_program(unsigned kind) {
    if (!kind || kind > VK_LIGHT_FLAT || !fx_module(kind))
        return 0;
    for (unsigned i = 1; i < FX_PROGRAMS; ++i)
        if (!s_fx.programs[i].kind) {
            FxProgram *program = &s_fx.programs[i];
            program->data = calloc(1, (size_t)fx_programs[kind - 1].bytes);
            if (!program->data)
                return 0;
            program->kind = kind;
            return i;
        }
    return 0;
}
int vk_light_location(unsigned program, const char *name) {
    if (!program || program >= FX_PROGRAMS || !s_fx.programs[program].kind)
        return -1;
    const VkLightProgramInfo *p = &fx_programs[s_fx.programs[program].kind - 1];
    for (int i = 0; i < p->fields; ++i)
        if (!strcmp(name, p->uniforms[i].name))
            return i;
    return -1;
}
void vk_light_use(unsigned program) {
    s_fx.state.program = program < FX_PROGRAMS ? program : 0;
}
static const VkLightUniform *fx_uniform(int location, FxProgram **program) {
    FxProgram *p = &s_fx.programs[s_fx.state.program];
    *program = p;
    if (!p->kind || location < 0 || location >= fx_programs[p->kind - 1].fields)
        return NULL;
    return &fx_programs[p->kind - 1].uniforms[location];
}
void vk_light_int(int location, int value) {
    FxProgram *p;
    const VkLightUniform *u = fx_uniform(location, &p);
    if (!u)
        return;
    if (u->kind) {
        if (u->binding < 32)
            p->samplers[u->binding] = value;
    } else
        memcpy(p->data + u->offset, &value, sizeof value);
}
void vk_light_float(int location, float value) {
    FxProgram *p;
    const VkLightUniform *u = fx_uniform(location, &p);
    if (u && !u->kind)
        memcpy(p->data + u->offset, &value, sizeof value);
}
void vk_light_vec(int location, int count, const float *values) {
    FxProgram *p;
    const VkLightUniform *u = fx_uniform(location, &p);
    if (u && !u->kind && count > 0 && count <= u->count)
        memcpy(p->data + u->offset, values, (size_t)count * 16);
}
void vk_light_vec4(int location, float x, float y, float z, float w) {
    const float v[] = {x, y, z, w};
    vk_light_vec(location, 1, v);
}
void vk_light_rect(int scissor, int x, int y, int w, int h) {
    int *r = scissor ? s_fx.state.scissor : s_fx.state.viewport;
    r[0] = x;
    r[1] = y;
    r[2] = w;
    r[3] = h;
}
static int *fx_cap(unsigned cap) {
    switch (cap) {
    case FX_BLEND:
        return &s_fx.state.blend;
    case FX_DEPTH:
        return &s_fx.state.depth;
    case FX_SCISSOR:
        return &s_fx.state.scissor_on;
    case FX_STENCIL:
        return &s_fx.state.stencil;
    case FX_CULL:
        return &s_fx.state.cull;
    default:
        return NULL;
    }
}
void vk_light_enable(unsigned cap, int on) {
    int *p = fx_cap(cap);
    if (p)
        *p = on != 0;
}
int vk_light_enabled(unsigned cap) {
    int *p = fx_cap(cap);
    return p && *p;
}
void vk_light_color(float r, float g, float b, float a) {
    s_fx.state.clear[0] = r;
    s_fx.state.clear[1] = g;
    s_fx.state.clear[2] = b;
    s_fx.state.clear[3] = a;
}
void vk_light_color_mask(int r, int g, int b, int a) {
    s_fx.state.color_mask = (r != 0) | ((g != 0) << 1) | ((b != 0) << 2) | ((a != 0) << 3);
}
void vk_light_depth_mask(int on) {
    s_fx.state.depth_write = on != 0;
}
void vk_light_depth_func(unsigned func) {
    s_fx.state.depth_func = func;
}
void vk_light_clear_depth(double value) {
    s_fx.state.depth_clear = (float)value;
}
void vk_light_blend_func(unsigned src, unsigned dst, unsigned src_a, unsigned dst_a) {
    s_fx.state.blend_func[0] = src;
    s_fx.state.blend_func[1] = dst;
    s_fx.state.blend_func[2] = src_a;
    s_fx.state.blend_func[3] = dst_a;
}
void vk_light_get(unsigned key, int *v) {
    switch (key) {
    case 0x8b8d:
        *v = (int)s_fx.state.program;
        break;
    case 0x84e0:
        *v = (int)s_fx.state.active + 0x84c0;
        break;
    case 0x8069:
        *v = (int)s_fx.state.bound[s_fx.state.active][0];
        break;
    case 0x8ca6:
        *v = (int)s_fx.state.draw;
        break;
    case 0x8caa:
        *v = (int)s_fx.state.read;
        break;
    case 0x0ba2:
        memcpy(v, s_fx.state.viewport, sizeof s_fx.state.viewport);
        break;
    case 0x0c10:
        memcpy(v, s_fx.state.scissor, sizeof s_fx.state.scissor);
        break;
    case 0x0b72:
        *v = s_fx.state.depth_write;
        break;
    case 0x0b74:
        *v = (int)s_fx.state.depth_func;
        break;
    case 0x0d33: {
        VkPhysicalDeviceProperties props;
        p_vkGetPhysicalDeviceProperties(s_phys, &props);
        *v = (int)props.limits.maxImageDimension2D;
        break;
    }
    case 0x80c9:
        *v = (int)s_fx.state.blend_func[0];
        break;
    case 0x80c8:
        *v = (int)s_fx.state.blend_func[1];
        break;
    case 0x80cb:
        *v = (int)s_fx.state.blend_func[2];
        break;
    case 0x80ca:
        *v = (int)s_fx.state.blend_func[3];
        break;
    case 0x8009:
    case 0x883d:
        *v = 0x8006;
        break;
    default:
        *v = 0;
        break;
    }
}
void vk_light_get_float(unsigned key, float *v) {
    if (key == 0x0b73)
        *v = s_fx.state.depth_clear;
    else if (key == 0x0c22)
        memcpy(v, s_fx.state.clear, sizeof s_fx.state.clear);
    else
        memset(v, 0, 4 * sizeof *v);
}
void vk_light_get_mask(unsigned char *v) {
    for (int i = 0; i < 4; ++i)
        v[i] = (s_fx.state.color_mask >> i) & 1;
}
static VkBlendFactor fx_factor(unsigned value) {
    switch (value) {
    case 0:
        return VK_BLEND_FACTOR_ZERO;
    case 1:
        return VK_BLEND_FACTOR_ONE;
    case 0x0302:
        return VK_BLEND_FACTOR_SRC_ALPHA;
    case 0x0303:
        return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 0x8003:
        return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case 0x8004:
        return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    default:
        return VK_BLEND_FACTOR_ONE;
    }
}
static VkPipeline fx_pipeline(unsigned kind) {
    FxFbo *f = s_fx.state.draw ? &s_fx.fbos[s_fx.state.draw] : NULL;
    int pass = f ? f->pass : 0, format = f ? 0 : (int)s_sc_format, n = f ? f->n : 1;
    int depth = f && f->depth && s_fx.state.depth, write = depth && s_fx.state.depth_write;
    for (int i = 0; i < s_fx.pipeline_count; ++i) {
        FxPipeline *p = &s_fx.pipelines[i];
        if (p->program == (int)kind && p->pass == pass && p->format == format && p->blend == s_fx.state.blend &&
            p->depth == depth && p->write == write && p->mask == s_fx.state.color_mask &&
            !memcmp(p->blend_func, s_fx.state.blend_func, sizeof p->blend_func))
            return p->pipeline;
    }
    if (!fx_module(kind) || s_fx.pipeline_count == FX_PIPELINES)
        return VK_NULL_HANDLE;
    FxModule *module = &s_fx.modules[kind];
    VkPipelineColorBlendAttachmentState colors[3] = {0};
    for (int i = 0; i < n; ++i) {
        colors[i].colorWriteMask = (VkColorComponentFlags)s_fx.state.color_mask;
        colors[i].blendEnable = s_fx.state.blend;
        colors[i].srcColorBlendFactor = fx_factor(s_fx.state.blend_func[0]);
        colors[i].dstColorBlendFactor = fx_factor(s_fx.state.blend_func[1]);
        colors[i].srcAlphaBlendFactor = fx_factor(s_fx.state.blend_func[2]);
        colors[i].dstAlphaBlendFactor = fx_factor(s_fx.state.blend_func[3]);
        colors[i].colorBlendOp = colors[i].alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = depth;
    ds.depthWriteEnable = write;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;
    VkPipeline pipeline =
        screen_pipeline_state(module->vert, module->frag, module->layout, f ? s_fx.passes[pass - 1].pass : s_pp_rp,
                              VK_SAMPLE_COUNT_1_BIT, &ds, (uint32_t)n, colors, NULL);
    if (!pipeline)
        return VK_NULL_HANDLE;
    FxPipeline *p = &s_fx.pipelines[s_fx.pipeline_count++];
    *p = (FxPipeline){.program = (int)kind,
                      .pass = pass,
                      .format = format,
                      .blend = s_fx.state.blend,
                      .depth = depth,
                      .write = write,
                      .mask = s_fx.state.color_mask,
                      .pipeline = pipeline};
    memcpy(p->blend_func, s_fx.state.blend_func, sizeof p->blend_func);
    return pipeline;
}
static int fx_begin_target(VkRect2D *extent) {
    if (!vk_light_complete())
        return fx_problem("framebuffer");
    FxFbo *f = s_fx.state.draw ? &s_fx.fbos[s_fx.state.draw] : NULL;
    VkRenderPassBeginInfo pass = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    VkClearValue black = {0};
    black.color.float32[3] = 1;
    if (f) {
        for (int a = 0; a < f->n; ++a)
            fx_barrier(&s_fx.images[f->color[a]], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        if (f->depth)
            fx_barrier(&s_fx.images[f->depth], VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        pass.renderPass = s_fx.passes[f->pass - 1].pass;
        pass.framebuffer = f->fb;
        pass.renderArea.extent = (VkExtent2D){(uint32_t)f->w, (uint32_t)f->h};
    } else {
        pass.renderPass = s_pp_rp;
        pass.framebuffer = pp_framebuffer(s_fx.image_index);
        pass.renderArea.extent = s_sc_extent;
        pass.clearValueCount = 1;
        pass.pClearValues = &black;
        if (!pass.framebuffer)
            return fx_problem("present framebuffer");
    }
    *extent = pass.renderArea;
    p_vkCmdBeginRenderPass(s_fx.cb, &pass, VK_SUBPASS_CONTENTS_INLINE);
    return 1;
}
static VkRect2D fx_scissor(VkRect2D all) {
    if (!s_fx.state.scissor_on)
        return all;
    const int *s = s_fx.state.scissor;
    int x = SDL_clamp(s[0], 0, (int)all.extent.width), y = SDL_clamp(s[1], 0, (int)all.extent.height);
    int end_x = SDL_clamp(s[0] + s[2], x, (int)all.extent.width),
        end_y = SDL_clamp(s[1] + s[3], y, (int)all.extent.height);
    return (VkRect2D){{x, y}, {(uint32_t)(end_x - x), (uint32_t)(end_y - y)}};
}
void vk_light_clear(unsigned mask) {
    if (s_fx.failed || !s_fx.state.draw)
        return;
    VkRect2D extent;
    if (!fx_begin_target(&extent))
        return;
    FxFbo *f = &s_fx.fbos[s_fx.state.draw];
    VkClearAttachment clear[4] = {0};
    uint32_t n = 0;
    if ((mask & 0x4000) && s_fx.state.color_mask)
        for (int i = 0; i < f->n; ++i) {
            clear[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            clear[n].colorAttachment = (uint32_t)i;
            memcpy(clear[n++].clearValue.color.float32, s_fx.state.clear, sizeof s_fx.state.clear);
        }
    if ((mask & 0x0100) && f->depth && s_fx.state.depth_write) {
        clear[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        clear[n++].clearValue.depthStencil.depth = s_fx.state.depth_clear;
    }
    VkClearRect region = {fx_scissor(extent), 0, 1};
    if (n && region.rect.extent.width && region.rect.extent.height)
        p_vkCmdClearAttachments(s_fx.cb, n, clear, 1, &region);
    p_vkCmdEndRenderPass(s_fx.cb);
}
void vk_light_draw(int first, int count) {
    if (s_fx.failed || count <= 0)
        return;
    FxProgram *p = &s_fx.programs[s_fx.state.program];
    if (!p->kind || !vk_light_complete()) {
        fx_problem("missing program or target");
        return;
    }
    unsigned kind = p->kind == VK_LIGHT_MIX && !s_fx.multisamples ? VK_LIGHT_MIX_SINGLE : p->kind;
    VkPipeline pipeline = fx_pipeline(kind);
    if (!pipeline) {
        fx_problem("graphics pipeline");
        return;
    }
    const VkLightProgramInfo *info = &fx_programs[kind - 1];
    FxModule *m = &s_fx.modules[kind];
    VkDescriptorSet set = fx_set(m->dsl);
    VkDeviceSize offset;
    FxUpload *data = fx_upload((size_t)info->bytes, &offset);
    if (!set || !data) {
        fx_problem("pass descriptors");
        return;
    }
    memcpy(data->map + offset, p->data, (size_t)info->bytes);
    VkDescriptorBufferInfo uniform = {data->buffer, offset, (VkDeviceSize)info->bytes};
    VkWriteDescriptorSet writes[32] = {0};
    VkDescriptorImageInfo images[32] = {0};
    uint32_t n = 1;
    writes[0] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                       .dstSet = set,
                                       .dstBinding = 0,
                                       .descriptorCount = 1,
                                       .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                       .pBufferInfo = &uniform};
    for (int i = 0; i < info->fields; ++i) {
        const VkLightUniform *u = &info->uniforms[i];
        if (!u->kind || !(info->active & (1u << u->binding)))
            continue;
        int unit = p->samplers[u->binding];
        unsigned id = unit >= 0 && unit < FX_UNITS ? s_fx.state.bound[unit][u->kind == 3] : 0;
        if (!id || id >= FX_IMAGES || !s_fx.images[id].view)
            id = u->kind == 2 ? VK_LIGHT_RAW : u->kind == 3 ? VK_LIGHT_COLOR_MS : s_fx.dummy;
        FxImage *tex = &s_fx.images[id];
        if (!tex->view) {
            fx_problem("sampled image");
            return;
        }
        VkImageLayout layout = tex->aspect == VK_IMAGE_ASPECT_COLOR_BIT
                                   ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                   : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        fx_barrier(tex, layout);
        images[n] = (VkDescriptorImageInfo){tex->linear ? s_pp_lin : s_pp_near, tex->view, layout};
        writes[n] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                           .dstSet = set,
                                           .dstBinding = (uint32_t)u->binding,
                                           .descriptorCount = 1,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                           .pImageInfo = &images[n]};
        ++n;
    }
    p_vkUpdateDescriptorSets(s_dev, n, writes, 0, NULL);
    VkRect2D all;
    if (!fx_begin_target(&all))
        return;
    const int *v = s_fx.state.viewport;
    VkRect2D clip = fx_scissor(all);
    if (v[2] > 0 && v[3] > 0 && clip.extent.width && clip.extent.height) {
        VkViewport vp = {(float)v[0], (float)v[1], (float)v[2], (float)v[3], 0, 1};
        p_vkCmdSetViewport(s_fx.cb, 0, 1, &vp);
        p_vkCmdSetScissor(s_fx.cb, 0, 1, &clip);
        p_vkCmdBindPipeline(s_fx.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        p_vkCmdBindDescriptorSets(s_fx.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, m->layout, 0, 1, &set, 0, NULL);
        p_vkCmdDraw(s_fx.cb, (uint32_t)count, 1, (uint32_t)first, 0);
        ++s_fx.draws;
        s_fx.executed |= 1u << (kind - 1);
        if (!s_fx.state.draw)
            s_fx.final_draw = 1;
    }
    p_vkCmdEndRenderPass(s_fx.cb);
}

static FxImage fx_external(VkImage image, VkImageView view, VkImageLayout *shared, VkImageLayout layout,
                           VkImageAspectFlags aspect, int width, int height, int linear) {
    return (FxImage){.image = image,
                     .view = view,
                     .layout = layout,
                     .shared_layout = shared,
                     .aspect = aspect,
                     .width = width,
                     .height = height,
                     .used = 1,
                     .linear = linear,
                     .external = 1};
}
static int fx_open_frame(VkCommandBuffer cb, uint32_t index, uint32_t frame) {
    FxFlight *slot = &s_fx.flight[frame];
    s_fx.cb = cb;
    s_fx.image_index = index;
    s_fx.slot = slot;
    s_fx.state = (FxState){
        .color_mask = 15, .depth_write = 1, .depth_clear = 1, .depth_func = 0x0201, .blend_func = {1, 0, 1, 0}};
    s_fx.failed = s_fx.final_draw = 0;
    if (!slot->alignment) {
        VkPhysicalDeviceProperties props;
        p_vkGetPhysicalDeviceProperties(s_phys, &props);
        slot->alignment = SDL_max((VkDeviceSize)16, SDL_max(props.limits.minUniformBufferOffsetAlignment,
                                                            props.limits.optimalBufferCopyOffsetAlignment));
    }
    const uint64_t generation = (uint64_t)s_frame_idx + 1;
    if (slot->generation != generation) {
        fx_collect(slot);
        for (FxUpload *u = slot->uploads; u; u = u->next)
            u->used = 0;
        for (FxDescriptors *d = slot->descriptors; d; d = d->next) {
            if (p_vkResetDescriptorPool(s_dev, d->pool, 0) != VK_SUCCESS)
                return fx_problem("descriptor pool reset");
            d->used = 0;
        }
        slot->current = NULL;
        slot->generation = generation;
    }
    if (!s_fx.dummy)
        s_fx.dummy = vk_light_image(0x8058, 1, 1);
    return s_fx.dummy != 0;
}
static int fx_resolve_depth(uint32_t frame, VkImageView depth, int width, int height, int top, int rows) {
    unsigned *id = &s_fx.depth_copy[frame], *fb = &s_fx.depth_fb[frame];
    if (*id && (s_fx.images[*id].width != width || s_fx.images[*id].height != height)) {
        vk_light_delete(1, 1, fb);
        vk_light_delete(0, 1, id);
        *id = *fb = 0;
    }
    if (!*id)
        *id = vk_light_image(0x822e, width, height);
    if (!*id)
        return 0;
    if (!*fb && !vk_light_target(fb, *id, 0))
        return 0;
    vk_light_fbo(0x8d40, *fb);
    if (!vk_light_complete())
        return 0;
    if (!s_fx.depth_layout) {
        VkPipelineLayoutCreateInfo info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &s_dsl_blit;
        if (p_vkCreatePipelineLayout(s_dev, &info, NULL, &s_fx.depth_layout) != VK_SUCCESS)
            return 0;
    }
    if (!s_fx.depth_module)
        s_fx.depth_module = make_module(spv_lighting_depth_frag, spv_lighting_depth_frag_size);
    if (!s_fx.depth_module)
        return 0;
    if (!s_fx.depth_pipe)
        s_fx.depth_pipe = screen_pipeline(s_pp_vs, s_fx.depth_module, s_fx.depth_layout,
                                          s_fx.passes[s_fx.fbos[*fb].pass - 1].pass, VK_SAMPLE_COUNT_1_BIT, NULL);
    if (!s_fx.depth_pipe)
        return 0;
    VkDescriptorSet set = fx_set(s_dsl_blit);
    if (!set)
        return 0;
    VkDescriptorImageInfo sampled = {s_pp_near, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &sampled;
    p_vkUpdateDescriptorSets(s_dev, 1, &write, 0, NULL);
    VkRect2D all;
    if (!fx_begin_target(&all))
        return 0;
    VkViewport viewport = {0, 0, (float)width, (float)height, 0, 1};
    VkRect2D rect = {{0, top}, {(uint32_t)width, (uint32_t)rows}};
    p_vkCmdSetViewport(s_fx.cb, 0, 1, &viewport);
    p_vkCmdSetScissor(s_fx.cb, 0, 1, &rect);
    p_vkCmdBindPipeline(s_fx.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_fx.depth_pipe);
    p_vkCmdBindDescriptorSets(s_fx.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s_fx.depth_layout, 0, 1, &set, 0, NULL);
    p_vkCmdDraw(s_fx.cb, 3, 1, 0, 0);
    p_vkCmdEndRenderPass(s_fx.cb);
    FxImage *copy = &s_fx.images[*id];
    fx_barrier(copy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    s_fx.images[VK_LIGHT_DEPTH] =
        fx_external(copy->image, copy->view, &copy->layout, copy->layout, copy->aspect, width, height, 0);
    vk_light_fbo(0x8d40, 0);
    return 1;
}
static int render_lighting(VkCommandBuffer cb, uint32_t index, uint32_t frame, int surface, int top, int height,
                           VkRect2D screen, VkImageView color, VkImageView depth, VkImageView shade, int mode,
                           int linear) {
    if (!fx_open_frame(cb, index, frame))
        return 0;
    int w = s_wide_w * s_scale, h = VRAM_H * s_scale;
    const VkImageAspectFlags rgb = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageLayout sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkMsSurface *ms = &s_ms_surfaces[surface];
    s_fx.multisamples = ms->fb ? (int)s_ms_count : 0;
    s_fx.images[VK_LIGHT_RAW] = fx_external(s_raw_img, s_raw_view, &s_raw_layout, sampled, rgb, VRAM_W, VRAM_H, 0);
    s_fx.images[VK_LIGHT_COLOR] =
        fx_external(s_wide_img[surface], color, &s_wide_layout[surface], sampled, rgb, w, h, linear);
    if (ms->fb) {
        if (!fx_resolve_depth(frame, depth, w, h, top * s_scale, height * s_scale))
            return fx_problem("multisample lighting depth");
        s_fx.images[VK_LIGHT_COLOR_MS] = fx_external(ms->color, ms->color_view, &ms->layout, sampled, rgb, w, h, 0);
    } else {
        s_fx.images[VK_LIGHT_DEPTH] = fx_external(s_wide_ds_img[surface], depth, NULL,
                                                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, DS_ASPECT, w, h, 0);
        s_fx.images[VK_LIGHT_COLOR_MS] = (FxImage){0};
    }
    VkAmbientTarget *ao = &s_ambient_targets[frame];
    FxImage *dummy = &s_fx.images[s_fx.dummy];
    s_fx.images[VK_LIGHT_SHADE] =
        shade ? fx_external(ao->image, shade, &ao->layout, sampled, rgb, ao->width, ao->height, 0)
              : fx_external(dummy->image, dummy->view, &dummy->layout, dummy->layout, rgb, 1, 1, 0);
    const int dw = (int)screen.extent.width, dh = (int)screen.extent.height;
    vk_light_rect(0, screen.offset.x, screen.offset.y, dw, dh);
    vk_light_rect(1, screen.offset.x, screen.offset.y, dw, dh);
    const uint16_t key = s_surface_clear[surface];
    const float clear[3] = {(key & 31) / 31.f, ((key >> 5) & 31) / 31.f, ((key >> 10) & 31) / 31.f};
    const int success = psx_ddgi_render_vk(s_between_drawing ? s_between_source_y : top, height, s_wide_w, s_scale, dw,
                                           dh, screen.offset.x, screen.offset.y, mode, s_view.focal_x, s_view.focal_y,
                                           s_view.pitch_sin, s_view.pitch_cos, s_between_drawing,
                                           s_between_drawing ? s_extra_alpha : 1.f, s_fx.multisamples, clear);
    if (success && s_fx.final_draw && !s_fx.failed) {
        ++s_fx.frames;
        return 1;
    }
    return 0;
}
static void lighting_shutdown(void) {
    psx_ddgi_end_vk();
    if (!s_dev)
        return;
    for (int i = 0; i < VK_FRAMES; ++i) {
        FxFlight *slot = &s_fx.flight[i];
        fx_collect(slot);
        free(slot->garbage.data);
        FxDescriptors *d = slot->descriptors;
        while (d) {
            FxDescriptors *next = d->next;
            p_vkDestroyDescriptorPool(s_dev, d->pool, NULL);
            free(d);
            d = next;
        }
        fx_upload_destroy(slot->uploads);
    }
    for (int i = 0; i < FX_FBOS; ++i)
        if (s_fx.fbos[i].fb)
            p_vkDestroyFramebuffer(s_dev, s_fx.fbos[i].fb, NULL);
    if (s_fx.depth_pipe)
        p_vkDestroyPipeline(s_dev, s_fx.depth_pipe, NULL);
    if (s_fx.depth_module)
        p_vkDestroyShaderModule(s_dev, s_fx.depth_module, NULL);
    if (s_fx.depth_layout)
        p_vkDestroyPipelineLayout(s_dev, s_fx.depth_layout, NULL);
    for (int i = 0; i < s_fx.pipeline_count; ++i)
        p_vkDestroyPipeline(s_dev, s_fx.pipelines[i].pipeline, NULL);
    for (int i = 0; i < s_fx.pass_count; ++i)
        p_vkDestroyRenderPass(s_dev, s_fx.passes[i].pass, NULL);
    for (int i = 0; i < FX_IMAGES; ++i)
        fx_destroy_image(&s_fx.images[i]);
    for (int i = 0; i < FX_PROGRAMS; ++i)
        free(s_fx.programs[i].data);
    for (unsigned i = 1; i < sizeof s_fx.modules / sizeof *s_fx.modules; ++i) {
        FxModule *m = &s_fx.modules[i];
        if (m->layout)
            p_vkDestroyPipelineLayout(s_dev, m->layout, NULL);
        if (m->dsl)
            p_vkDestroyDescriptorSetLayout(s_dev, m->dsl, NULL);
        if (m->vert)
            p_vkDestroyShaderModule(s_dev, m->vert, NULL);
        if (m->frag)
            p_vkDestroyShaderModule(s_dev, m->frag, NULL);
    }
    memset(&s_fx, 0, sizeof s_fx);
}

#ifdef PSX_VK_SHOWN_CAPTURE
static void lighting_capture(void) {
    fprintf(stderr, "vulkan lighting: presented=%llu passes=%llu programs=0x%x\n", (unsigned long long)s_fx.frames,
            (unsigned long long)s_fx.draws, s_fx.executed);
}
#endif
