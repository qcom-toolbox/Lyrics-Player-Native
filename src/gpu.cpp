#include "gpu.h"

#include "include/core/SkColorSpace.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/gl/GrGLBackendSurface.h"
#include "include/gpu/ganesh/gl/GrGLAssembleInterface.h"
#include "include/gpu/ganesh/gl/GrGLDirectContext.h"
#include "include/gpu/ganesh/gl/GrGLInterface.h"

namespace {

// --------------------------------------------------------------- CPU raster
class RasterGpu final : public Gpu {
public:
    RasterGpu(SDL_Window* w, bool vsync) : window_(w) {
        SDL_SetWindowSurfaceVSync(window_, vsync ? 1 : SDL_WINDOW_SURFACE_VSYNC_DISABLED);
    }
    SkCanvas* beginFrame(int, int) override {
        SDL_Surface* s = SDL_GetWindowSurface(window_);
        if (!s) return nullptr;
        SkColorType ct;
        switch (s->format) {
            case SDL_PIXELFORMAT_XRGB8888:
            case SDL_PIXELFORMAT_ARGB8888: ct = kBGRA_8888_SkColorType; break;
            case SDL_PIXELFORMAT_XBGR8888:
            case SDL_PIXELFORMAT_ABGR8888: ct = kRGBA_8888_SkColorType; break;
            default: return nullptr;
        }
        SkImageInfo info = SkImageInfo::Make(s->w, s->h, ct, kPremul_SkAlphaType, SkColorSpace::MakeSRGB());
        surface_ = SkSurfaces::WrapPixels(info, s->pixels, static_cast<size_t>(s->pitch));
        return surface_ ? surface_->getCanvas() : nullptr;
    }
    void endFrame() override {
        surface_.reset();
        SDL_UpdateWindowSurface(window_);
    }
    GpuApi api() const override { return GpuApi::Software; }

private:
    SDL_Window* window_;
    sk_sp<SkSurface> surface_;
};

#ifndef __APPLE__
// --------------------------------------------------------------- OpenGL
class GLGpu final : public Gpu {
public:
    static std::unique_ptr<GLGpu> make(SDL_Window* w, bool vsync) {
        auto g = std::unique_ptr<GLGpu>(new GLGpu);
        g->window_ = w;
        g->gl_ = SDL_GL_CreateContext(w);
        if (!g->gl_) return nullptr;
        SDL_GL_MakeCurrent(w, g->gl_);
        if (!vsync) {
            SDL_GL_SetSwapInterval(0);
        } else if (!SDL_GL_SetSwapInterval(-1)) { // adaptive when offered
            SDL_GL_SetSwapInterval(1);
        }
        // Function pointers through SDL, so it works the same on GLX, EGL
        // (Wayland) and WGL.
        auto iface = GrGLMakeAssembledInterface(nullptr, [](void*, const char* name) -> GrGLFuncPtr {
            return reinterpret_cast<GrGLFuncPtr>(SDL_GL_GetProcAddress(name));
        });
        if (!iface) return nullptr;
        g->ctx_ = GrDirectContexts::MakeGL(iface);
        if (!g->ctx_) return nullptr;
        return g;
    }
    ~GLGpu() override {
        surface_.reset();
        if (ctx_) ctx_->abandonContext();
        ctx_.reset();
        if (gl_) SDL_GL_DestroyContext(gl_);
    }
    SkCanvas* beginFrame(int pw, int ph) override {
        if (!surface_ || pw != w_ || ph != h_) {
            w_ = pw;
            h_ = ph;
            GrGLFramebufferInfo fb{0, 0x8058 /* GL_RGBA8 */};
            int samples = 0, stencil = 8;
            auto rt = GrBackendRenderTargets::MakeGL(pw, ph, samples, stencil, fb);
            SkSurfaceProps props;
            surface_ = SkSurfaces::WrapBackendRenderTarget(ctx_.get(), rt, kBottomLeft_GrSurfaceOrigin,
                                                           kRGBA_8888_SkColorType, SkColorSpace::MakeSRGB(), &props);
        }
        return surface_ ? surface_->getCanvas() : nullptr;
    }
    void endFrame() override {
        ctx_->flushAndSubmit(surface_.get());
        SDL_GL_SwapWindow(window_);
    }
    GpuApi api() const override { return GpuApi::OpenGL; }

private:
    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    sk_sp<GrDirectContext> ctx_;
    sk_sp<SkSurface> surface_;
    int w_ = 0, h_ = 0;
};
#endif

} // namespace

std::unique_ptr<Gpu> makeRasterGpu(SDL_Window* window, bool vsync) { return std::make_unique<RasterGpu>(window, vsync); }

const char* gpuApiName(GpuApi api) {
    switch (api) {
        case GpuApi::Metal: return "Metal";
        case GpuApi::Vulkan: return "Vulkan";
        case GpuApi::OpenGL: return "OpenGL";
        case GpuApi::Software: return "Software";
    }
    return "";
}

std::vector<GpuApi> Gpu::candidates(bool gpuAcceleration) {
    std::vector<GpuApi> apis;
    if (gpuAcceleration) {
#ifdef __APPLE__
        apis.push_back(GpuApi::Metal);
#else
#ifdef SK_VULKAN
        if (!SDL_getenv("PEARLYRICS_NO_VULKAN")) apis.push_back(GpuApi::Vulkan);
#endif
        apis.push_back(GpuApi::OpenGL);
#endif
    }
    apis.push_back(GpuApi::Software);
    return apis;
}

SDL_WindowFlags Gpu::windowFlags(GpuApi api) {
    switch (api) {
        case GpuApi::Metal: return SDL_WINDOW_METAL;
        case GpuApi::Vulkan: return SDL_WINDOW_VULKAN;
        case GpuApi::OpenGL:
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            return SDL_WINDOW_OPENGL;
        case GpuApi::Software: return 0;
    }
    return 0;
}

std::unique_ptr<Gpu> Gpu::make(GpuApi api, SDL_Window* window, bool vsync) {
    switch (api) {
#ifdef __APPLE__
        case GpuApi::Metal: return makeMetalGpu(window, vsync);
#endif
#ifdef SK_VULKAN
        case GpuApi::Vulkan: return makeVulkanGpu(window, vsync);
#endif
#ifndef __APPLE__
        case GpuApi::OpenGL:
            if (auto g = GLGpu::make(window, vsync)) return g;
            return nullptr;
#endif
        case GpuApi::Software: return makeRasterGpu(window, vsync);
        default: return nullptr;
    }
}
