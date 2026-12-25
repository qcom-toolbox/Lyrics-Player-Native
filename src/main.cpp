// PearLyrics native: animated synced lyrics for Pear Music Desktop, drawn
// with Skia on the GPU — no web view, HTML or CSS.
#include "app.h"
#include "art.h"
#include "core.h"
#include "gpu.h"
#include "net.h"
#include "panel.h"
#include "settings.h"
#include "stage.h"
#include "text.h"

#include "include/core/SkPixmap.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace {

#if !defined(__APPLE__)
// Linux and Windows take the window icon from here; macOS uses the bundle's.
void setWindowIcon(SDL_Window* window) {
    const char* base = SDL_GetBasePath();
    std::string dir = base ? base : "";
    for (const std::string& p : {dir + "icon.png", dir + "../share/icons/hicolor/512x512/apps/pearlyrics.png",
                                 dir + "../resources/icon.png", std::string("resources/icon.png")}) {
        std::ifstream in(utf8Path(p), std::ios::binary);
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        auto img = art::decode(ss.str());
        if (!img) continue;
        SkPixmap pm;
        sk_sp<SkImage> raster = img->makeRasterImage(nullptr);
        if (!raster || !raster->peekPixels(&pm)) continue;
        SDL_PixelFormat fmt = pm.colorType() == kBGRA_8888_SkColorType ? SDL_PIXELFORMAT_ARGB8888 : SDL_PIXELFORMAT_ABGR8888;
        SDL_Surface* s = SDL_CreateSurfaceFrom(pm.width(), pm.height(), fmt, const_cast<void*>(pm.addr()),
                                               static_cast<int>(pm.rowBytes()));
        if (s) {
            SDL_SetWindowIcon(window, s);
            SDL_DestroySurface(s);
        }
        return;
    }
}
#endif

SDL_Window* createWindow(SDL_WindowFlags apiFlags) {
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN | apiFlags;
    SDL_Window* w = SDL_CreateWindow("Pear Music Animated Lyrics", 1000, 600, flags);
    if (w) SDL_SetWindowMinimumSize(w, 640, 400);
    return w;
}

} // namespace

int main(int, char**) {
    SDL_SetAppMetadata("PearLyrics", APP_VERSION, "io.github.qcomtoolbox.PearLyricsNative");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    storage::load();
    renderSettings::Values rs = renderSettings::load();
    netInit();
    text::init();
    art::initCodecs();

    // Best API first (Metal, or Vulkan then OpenGL); each needs its own kind
    // of window, so a failed attempt starts over with a new one. Software
    // rendering always works.
    SDL_Window* window = nullptr;
    std::unique_ptr<Gpu> gpu;
    for (GpuApi api : Gpu::candidates(rs.gpuAcceleration)) {
        window = createWindow(Gpu::windowFlags(api));
        if (!window) {
            SDL_Log("window for %s failed: %s", gpuApiName(api), SDL_GetError());
            continue;
        }
        gpu = Gpu::make(api, window, rs.vsync);
        if (gpu) break;
        SDL_DestroyWindow(window);
        window = nullptr;
    }
    if (!gpu || !window) {
        SDL_Log("no window: %s", SDL_GetError());
        return 1;
    }
#if !defined(__APPLE__)
    setWindowIcon(window);
#endif

    auto app = std::make_unique<App>();
    app->setRenderStatus(rs.gpuAcceleration, rs.vsync, gpu->onGpu(), gpuApiName(gpu->api()));
    Panel panel(*app, window);
    app->start();
    SDL_ShowWindow(window);

    std::map<SDL_SystemCursor, SDL_Cursor*> cursors;
    SDL_SystemCursor currentCursor = SDL_SYSTEM_CURSOR_DEFAULT;

    bool running = true;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    running = false;
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    panel.mouseMove(e.motion.x, e.motion.y);
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (e.button.button == SDL_BUTTON_LEFT) panel.mouseDown(e.button.x, e.button.y, e.button.clicks);
                    break;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    if (e.button.button == SDL_BUTTON_LEFT) panel.mouseUp(e.button.x, e.button.y);
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    panel.wheel(e.wheel.mouse_x, e.wheel.mouse_y, e.wheel.y);
                    break;
                case SDL_EVENT_KEY_DOWN:
                    // F11 toggles fullscreen (Electron's default menu did this).
                    if (e.key.key == SDLK_F11) {
                        if (!e.key.repeat) {
                            bool full = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN;
                            if (!SDL_SetWindowFullscreen(window, !full)) SDL_Log("fullscreen failed: %s", SDL_GetError());
                        }
                        break;
                    }
                    panel.keyDown(e.key.key, e.key.mod);
                    break;
                case SDL_EVENT_TEXT_INPUT:
                    panel.textInput(e.text.text);
                    break;
                default:
                    break;
            }
        }
        if (!running) break;

        MainLoop::get().run();

        int w = 0, h = 0, pw = 0, ph = 0;
        SDL_GetWindowSize(window, &w, &h);
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        if (w <= 0 || h <= 0 || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) {
            SDL_Delay(16);
            continue;
        }
        app->viewW = static_cast<float>(w);
        app->viewH = static_cast<float>(h);
        double now = nowMs();
        app->frame(now);

        SkCanvas* canvas = gpu->beginFrame(pw, ph);
        if (canvas) {
            canvas->save();
            canvas->scale(static_cast<float>(pw) / static_cast<float>(w), static_cast<float>(ph) / static_cast<float>(h));
            drawStage(canvas, *app, now, static_cast<float>(w), static_cast<float>(h));
            panel.draw(canvas, now, static_cast<float>(w), static_cast<float>(h));
            canvas->restore();
            gpu->endFrame();
        } else {
            SDL_Delay(4);
        }

        SDL_SystemCursor want = panel.cursor();
        if (want != currentCursor) {
            if (!cursors[want]) cursors[want] = SDL_CreateSystemCursor(want);
            SDL_SetCursor(cursors[want]);
            currentCursor = want;
        }
    }

    storage::flush();
    app.reset();
    releaseStageCaches();
    gpu.reset();
    for (auto& [k, c] : cursors) if (c) SDL_DestroyCursor(c);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
