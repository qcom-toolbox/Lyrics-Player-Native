#include "gpu.h"

#include "include/core/SkColorSpace.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/gl/GrGLBackendSurface.h"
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
    bool onGpu() const override { return false; }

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
        auto iface = GrGLMakeNativeInterface();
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
    bool onGpu() const override { return true; }
    GrDirectContext* context() override { return ctx_.get(); }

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

SDL_WindowFlags Gpu::windowFlags(bool gpuAcceleration) {
    if (!gpuAcceleration) return 0;
#ifdef __APPLE__
    return SDL_WINDOW_METAL;
#else
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    return SDL_WINDOW_OPENGL;
#endif
}

std::unique_ptr<Gpu> Gpu::create(SDL_Window* window, bool gpuAcceleration, bool vsync) {
    if (gpuAcceleration) {
#ifdef __APPLE__
        if (auto g = makeMetalGpu(window, vsync)) return g;
#else
        if (auto g = GLGpu::make(window, vsync)) return g;
#endif
    }
    return makeRasterGpu(window, vsync);
}
