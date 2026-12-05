// Where frames are drawn: Skia on the GPU (Metal on macOS, OpenGL on
// Windows/Linux) or, with GPU Acceleration off, Skia's CPU rasterizer
// blitted to the window.
#pragma once

#include "include/core/SkCanvas.h"
#include "include/core/SkSurface.h"

#include <SDL3/SDL.h>

#include <memory>
#include <string>

class GrDirectContext;

class Gpu {
public:
    virtual ~Gpu() = default;
    // Canvas for a frame of pixelW x pixelH, or null to skip this frame.
    virtual SkCanvas* beginFrame(int pixelW, int pixelH) = 0;
    virtual void endFrame() = 0;
    virtual bool onGpu() const = 0;
    virtual GrDirectContext* context() { return nullptr; }

    // SDL window flags the backend needs.
    static SDL_WindowFlags windowFlags(bool gpuAcceleration);
    // GPU backend when asked for and available, else the CPU one.
    static std::unique_ptr<Gpu> create(SDL_Window* window, bool gpuAcceleration, bool vsync);
};

std::unique_ptr<Gpu> makeRasterGpu(SDL_Window* window, bool vsync);
#ifdef __APPLE__
std::unique_ptr<Gpu> makeMetalGpu(SDL_Window* window, bool vsync);
#endif
