#include "gpu.h"

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include "include/core/SkColorSpace.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mtl/GrMtlBackendContext.h"
#include "include/gpu/ganesh/mtl/GrMtlBackendSurface.h"
#include "include/gpu/ganesh/mtl/GrMtlDirectContext.h"
#include "include/gpu/ganesh/mtl/GrMtlTypes.h"

namespace {

class MetalGpu final : public Gpu {
public:
    bool init(SDL_Window* window, bool vsync) {
        view_ = SDL_Metal_CreateView(window);
        if (!view_) return false;
        layer_ = (__bridge CAMetalLayer*)SDL_Metal_GetLayer(view_);
        device_ = MTLCreateSystemDefaultDevice();
        if (!layer_ || !device_) return false;
        queue_ = [device_ newCommandQueue];
        layer_.device = device_;
        layer_.pixelFormat = MTLPixelFormatBGRA8Unorm;
        // Skia reads the frame back for the panel's backdrop blur.
        layer_.framebufferOnly = NO;
        layer_.displaySyncEnabled = vsync;
        layer_.maximumDrawableCount = 3;
        // Like Chrome: draw in sRGB and let the system convert for the display.
        CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        layer_.colorspace = srgb;
        CGColorSpaceRelease(srgb);
        layer_.opaque = YES;

        GrMtlBackendContext be;
        be.fDevice.retain((__bridge GrMTLHandle)device_);
        be.fQueue.retain((__bridge GrMTLHandle)queue_);
        ctx_ = GrDirectContexts::MakeMetal(be);
        return ctx_ != nullptr;
    }

    ~MetalGpu() override {
        surface_.reset();
        if (ctx_) ctx_->abandonContext();
        ctx_.reset();
        if (view_) SDL_Metal_DestroyView(view_);
    }

    SkCanvas* beginFrame(int pw, int ph) override {
        @autoreleasepool {
            if (pw <= 0 || ph <= 0) return nullptr;
            CGSize size = CGSizeMake(pw, ph);
            if (!CGSizeEqualToSize(layer_.drawableSize, size)) layer_.drawableSize = size;
            drawable_ = [layer_ nextDrawable];
            if (!drawable_) return nullptr;
            GrMtlTextureInfo info;
            info.fTexture.retain((__bridge GrMTLHandle)drawable_.texture);
            GrBackendRenderTarget rt = GrBackendRenderTargets::MakeMtl(pw, ph, info);
            SkSurfaceProps props;
            surface_ = SkSurfaces::WrapBackendRenderTarget(ctx_.get(), rt, kTopLeft_GrSurfaceOrigin,
                                                           kBGRA_8888_SkColorType, SkColorSpace::MakeSRGB(), &props);
            return surface_ ? surface_->getCanvas() : nullptr;
        }
    }

    void endFrame() override {
        @autoreleasepool {
            ctx_->flushAndSubmit(surface_.get());
            surface_.reset();
            id<MTLCommandBuffer> cb = [queue_ commandBuffer];
            [cb presentDrawable:drawable_];
            [cb commit];
            drawable_ = nil;
        }
    }

    bool onGpu() const override { return true; }
    GrDirectContext* context() override { return ctx_.get(); }

private:
    SDL_MetalView view_ = nullptr;
    CAMetalLayer* layer_ = nil;
    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<CAMetalDrawable> drawable_ = nil;
    sk_sp<GrDirectContext> ctx_;
    sk_sp<SkSurface> surface_;
};

} // namespace

std::unique_ptr<Gpu> makeMetalGpu(SDL_Window* window, bool vsync) {
    auto g = std::make_unique<MetalGpu>();
    if (!g->init(window, vsync)) return nullptr;
    return g;
}
