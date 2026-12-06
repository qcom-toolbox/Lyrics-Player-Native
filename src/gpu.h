// Where frames are drawn: Skia on the GPU (Metal on macOS, Vulkan on
// Windows/Linux with OpenGL as the fallback) or, with GPU Acceleration off or
// no working GPU API, Skia's CPU rasterizer blitted to the window.
#pragma once

#include "include/core/SkCanvas.h"
#include "include/core/SkSurface.h"

#include <SDL3/SDL.h>

#include <memory>
#include <string>
#include <vector>

class GrDirectContext;

enum class GpuApi { Metal, Vulkan, OpenGL, Software };

const char* gpuApiName(GpuApi api);

class Gpu {
public:
    virtual ~Gpu() = default;
    // Canvas for a frame of pixelW x pixelH, or null to skip this frame.
    virtual SkCanvas* beginFrame(int pixelW, int pixelH) = 0;
    virtual void endFrame() = 0;
    virtual GpuApi api() const = 0;
    bool onGpu() const { return api() != GpuApi::Software; }

    // The APIs to try, best first; Software is always last and always works.
    static std::vector<GpuApi> candidates(bool gpuAcceleration);
    // SDL window flags a window needs for this API (each API wants its own
    // kind of window, so a failed attempt means a new window).
    static SDL_WindowFlags windowFlags(GpuApi api);
    // The backend, or null when this API isn't available here.
    static std::unique_ptr<Gpu> make(GpuApi api, SDL_Window* window, bool vsync);
};

std::unique_ptr<Gpu> makeRasterGpu(SDL_Window* window, bool vsync);
#ifdef __APPLE__
std::unique_ptr<Gpu> makeMetalGpu(SDL_Window* window, bool vsync);
#endif
#ifdef SK_VULKAN
std::unique_ptr<Gpu> makeVulkanGpu(SDL_Window* window, bool vsync);
#endif
