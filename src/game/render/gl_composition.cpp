#include "gl_composition.h"

#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>

namespace {
using Microsoft::WRL::ComPtr;
using WglDeviceOpen = HANDLE(WINAPI *)(void *);
using WglDeviceClose = BOOL(WINAPI *)(HANDLE);
using WglRegister = HANDLE(WINAPI *)(HANDLE, void *, unsigned, unsigned, unsigned);
using WglUnregister = BOOL(WINAPI *)(HANDLE, HANDLE);
using WglTransfer = BOOL(WINAPI *)(HANDLE, int, HANDLE *);
using WglExtensions = const char *(WINAPI *)(HDC);
using WglCurrentDC = HDC(WINAPI *)();

struct SystemLibrary {
    HMODULE handle = nullptr;
    ~SystemLibrary() { if (handle) FreeLibrary(handle); }

    template <class Function>
    Function load(const wchar_t *library, const char *procedure) {
        handle = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return handle ? reinterpret_cast<Function>(GetProcAddress(handle, procedure)) : nullptr;
    }
};

bool extension(const char *names, const char *name) {
    const auto length = std::strlen(name);
    if (!names || !length) return false;
    for (const char *entry = names; (entry = std::strstr(entry, name)) != nullptr; entry += length) {
        if ((entry == names || entry[-1] == ' ') && (!entry[length] || entry[length] == ' ')) return true;
    }
    return false;
}

std::mutex visual_lock;
GlComposition *visible = nullptr;
std::atomic<bool> interop_failed{false};
}  // namespace

struct GlComposition {
    SystemLibrary d3d, dcomp;
    ComPtr<ID3D11Device> device;
    ComPtr<IDCompositionDevice> compositor;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11DeviceContext> context;
    HANDLE interop = nullptr, object = nullptr;
    WglTransfer lock = nullptr, unlock = nullptr;
    WglUnregister unregister_object = nullptr;
    WglDeviceClose close = nullptr;
    HWND window = nullptr;
    int width = 0, height = 0;
    bool locked = false, detaching = false, retiring = false;
    bool closed = false, driver_retained = false;

    bool fits() const {
        RECT area{};
        return GetClientRect(window, &area) && area.right == width && area.bottom == height;
    }

    bool initialize(GlPlatformResolve resolve, unsigned renderbuffer) {
        auto current = reinterpret_cast<WglCurrentDC>(resolve("wglGetCurrentDC"));
        auto extensions = reinterpret_cast<WglExtensions>(resolve("wglGetExtensionsStringARB"));
        HDC dc = current ? current() : nullptr;
        if (!dc || !extensions || !extension(extensions(dc), "WGL_NV_DX_interop2")) return false;
        PIXELFORMATDESCRIPTOR format{};
        if (!DescribePixelFormat(dc, GetPixelFormat(dc), sizeof(format), &format) ||
            !(format.dwFlags & PFD_DOUBLEBUFFER) || format.iPixelType != PFD_TYPE_RGBA ||
            format.cRedBits != 8 || format.cGreenBits != 8 || format.cBlueBits != 8) return false;
        auto open = reinterpret_cast<WglDeviceOpen>(resolve("wglDXOpenDeviceNV"));
        auto register_object = reinterpret_cast<WglRegister>(resolve("wglDXRegisterObjectNV"));
        lock = reinterpret_cast<WglTransfer>(resolve("wglDXLockObjectsNV"));
        unlock = reinterpret_cast<WglTransfer>(resolve("wglDXUnlockObjectsNV"));
        unregister_object = reinterpret_cast<WglUnregister>(resolve("wglDXUnregisterObjectNV"));
        close = reinterpret_cast<WglDeviceClose>(resolve("wglDXCloseDeviceNV"));
        if (!open || !register_object || !lock || !unlock || !unregister_object || !close) return false;
        window = WindowFromDC(dc);
        RECT client{};
        if (!window || !GetClientRect(window, &client) || client.right < 1 || client.bottom < 1) return false;
        width = client.right;
        height = client.bottom;
        auto create = d3d.load<decltype(&D3D11CreateDevice)>(L"d3d11.dll", "D3D11CreateDevice");
        auto compose = dcomp.load<decltype(&DCompositionCreateDevice)>(L"dcomp.dll", "DCompositionCreateDevice");
        if (!create || !compose) return false;
        if (FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                          D3D11_SDK_VERSION, &device, nullptr, nullptr))) return false;
        ComPtr<IDXGIDevice1> queue;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(device.As(&queue)) || FAILED(queue->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))) || FAILED(queue->SetMaximumFrameLatency(1))) return false;
        ComPtr<IDXGIAdapter3> memory;
        DXGI_QUERY_VIDEO_MEMORY_INFO local{};
        if (FAILED(adapter.As(&memory)) || FAILED(memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)))
            return false;
        // At 1440p DXGI reported 55 MiB for setup. Total board usage during playback rose by about 360 MiB.
        const std::uint64_t bytes = std::uint64_t(width) * height * 4;
        if (local.CurrentUsage > local.Budget || local.Budget - local.CurrentUsage < bytes * 4 + (384ull << 20)) return false;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        if (FAILED(compose(queue.Get(), IID_PPV_ARGS(&compositor))) ||
            FAILED(compositor->CreateTargetForHwnd(window, FALSE, &target)) ||
            FAILED(factory->CreateSwapChainForComposition(device.Get(), &desc, nullptr, &chain)) ||
            FAILED(compositor->CreateVisual(&visual)) || FAILED(visual->SetContent(chain.Get())) ||
            FAILED(visual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR)) ||
            FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
        D3D11_TEXTURE2D_DESC texture{};
        texture.Width = width;
        texture.Height = height;
        texture.MipLevels = texture.ArraySize = 1;
        texture.Format = desc.Format;
        texture.SampleDesc.Count = 1;
        texture.Usage = D3D11_USAGE_DEFAULT;
        texture.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&texture, nullptr, &image))) return false;
        device->GetImmediateContext(&context);
        interop = open(device.Get());
        if (!interop) return false;
        constexpr unsigned kRenderbuffer = 0x8D41, kReadWrite = 1;
        object = register_object(interop, image.Get(), renderbuffer, kRenderbuffer, kReadWrite);
        return object != nullptr;
    }

    bool unresolved() {
        retiring = true;
        BOOL valid = TRUE;
        if (SUCCEEDED(compositor->CheckDeviceState(&valid)) && !valid) {
            target.Reset();
            visible = nullptr;
        }
        return false;
    }

    bool detach() {
        if (FAILED(target->SetRoot(nullptr)) || FAILED(compositor->Commit())) {
            // An empty visual also releases the SDL surface. Retry a refused handoff on the next ordinary swap.
            retiring = true;
            if (FAILED(visual->SetContent(nullptr)) || FAILED(compositor->Commit())) {
                return unresolved();
            }
        }
        if (FAILED(compositor->WaitForCommitCompletion())) {
            return unresolved();
        }
        if (retiring) target.Reset();
        else detaching = true;
        visible = nullptr;
        return true;
    }
};

extern "C" GlComposition *gl_composition_open(GlPlatformResolve resolve, unsigned renderbuffer, int *width, int *height) {
    if (!resolve || !renderbuffer || !width || !height || interop_failed.load() || gl_composition_visible()) return nullptr;
    auto *surface = new (std::nothrow) GlComposition;
    if (!surface) return nullptr;
    if (!surface->initialize(resolve, renderbuffer)) {
        gl_composition_close(surface);
        return nullptr;
    }
    *width = surface->width;
    *height = surface->height;
    return surface;
}

extern "C" int gl_composition_lock(GlComposition *surface) {
    if (!surface || surface->locked || !surface->object || !surface->lock(surface->interop, 1, &surface->object)) return 0;
    surface->locked = true;
    return 1;
}

extern "C" int gl_composition_unlock(GlComposition *surface) {
    if (!surface || !surface->locked || !surface->unlock(surface->interop, 1, &surface->object)) return 0;
    surface->locked = false;
    return 1;
}

/* An unsuccessful Present followed by a failed WGL lock must not discard the finished picture. */
extern "C" int gl_composition_read(GlComposition *surface, void *pixels, size_t capacity) {
    if (!surface || surface->locked || !pixels) return 0;
    D3D11_TEXTURE2D_DESC desc{};
    surface->image->GetDesc(&desc);
    const size_t stride = static_cast<size_t>(desc.Width) * 4;
    if (!stride || desc.Height > capacity / stride || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(surface->device->CreateTexture2D(&desc, nullptr, &staging))) return 0;
    surface->context->CopyResource(staging.Get(), surface->image.Get());
    D3D11_MAPPED_SUBRESOURCE data{};
    if (FAILED(surface->context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &data))) return 0;
    const bool valid = data.pData && data.RowPitch >= stride;
    if (valid) {
        for (size_t row = 0; row < desc.Height; ++row)
            std::memcpy(static_cast<unsigned char *>(pixels) + row * stride,
                        static_cast<const unsigned char *>(data.pData) + row * data.RowPitch, stride);
    }
    surface->context->Unmap(staging.Get(), 0);
    return valid;
}

extern "C" int gl_composition_prepare(GlComposition *surface) {
    if (!surface || surface->locked) return 0;
    std::lock_guard<std::mutex> guard(visual_lock);
    BOOL valid = FALSE;
    if (!surface->target || surface->retiring || FAILED(surface->compositor->CheckDeviceState(&valid)) || !valid) return 0;
    surface->context->CopyResource(surface->back.Get(), surface->image.Get());
    return 1;
}

static int submit_swap(GlComposition *surface, int timed) {
    const HRESULT result = surface->chain->Present(0, timed ? DXGI_PRESENT_DO_NOT_WAIT : 0);
    if (timed && result == DXGI_ERROR_WAS_STILL_DRAWING) return GL_OUTPUT_BUSY;
    return result == S_OK;
}

extern "C" int gl_composition_present(GlComposition *surface, int endpoint, GlOutputClock now,
                                      uint64_t expires, uint64_t *submitted) {
    if (!surface || surface->locked) return 0;
    std::lock_guard<std::mutex> guard(visual_lock);
    if (!surface->target || surface->retiring || (visible && visible != surface)) return 0;
    if (!visible && (!endpoint || expires)) return GL_OUTPUT_WAIT_FOR_ENDPOINT;
    if (surface->detaching) {
        if (FAILED(surface->compositor->WaitForCommitCompletion())) return 0;
        surface->detaching = false;
    }
    if (!surface->fits()) return GL_OUTPUT_RESIZED;
    const int result = gl_output_submit(surface, now, expires, submitted, submit_swap);
    if (visible || result != 1) return result;
    // Prime the detached chain before making it visible. The GL image stays available for an SDL fallback.
    if (!surface->fits()) return GL_OUTPUT_RESIZED;
    if (FAILED(surface->target->SetRoot(surface->visual.Get())) || FAILED(surface->compositor->Commit())) {
        surface->target.Reset();
        return 0;
    }
    // Keep the pending target under visual_lock so even a failed wait requires an explicit detach.
    visible = surface;
    if (FAILED(surface->compositor->WaitForCommitCompletion())) {
        surface->retiring = true;
        return 0;
    }
    return 1;
}

extern "C" int gl_composition_visible() {
    std::lock_guard<std::mutex> guard(visual_lock);
    return visible != nullptr;
}

static void release_detached(GlComposition *surface) {
    if (surface->driver_retained) {
        // The driver may still own the device or object. Bound the damage to a single failed teardown.
        surface->target.Reset();
        surface->visual.Reset();
        surface->compositor.Reset();
        surface->back.Reset();
        surface->chain.Reset();
        surface->context.Reset();
        if (!surface->object) surface->image.Reset();
        return;
    }
    delete surface;
}

extern "C" int gl_composition_hide() {
    std::lock_guard<std::mutex> guard(visual_lock);
    GlComposition *surface = visible;
    if (!surface) return 1;
    const int accepted = surface->detach();
    if (surface->closed && visible != surface) release_detached(surface);
    return accepted;
}

extern "C" GlCompositionClose gl_composition_close(GlComposition *surface) {
    if (!surface) return {1, 1};
    std::lock_guard<std::mutex> guard(visual_lock);
    if (visible == surface) surface->detach();
    if (surface->locked) gl_composition_unlock(surface);
    if (surface->object && !surface->locked && surface->unregister_object(surface->interop, surface->object))
        surface->object = nullptr;
    if (surface->interop && !surface->close(surface->interop)) {
        interop_failed.store(true);
        surface->driver_retained = true;
    }
    // Only the owner can close WGL. The next SDL swap can finish the desktop transaction on either context.
    surface->closed = true;
    const GlCompositionClose result = {!surface->driver_retained, visible != surface};
    if (result.detached) release_detached(surface);
    return result;
}
