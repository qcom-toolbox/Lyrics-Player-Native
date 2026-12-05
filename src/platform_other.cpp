// Windows and Linux.
#include "platform.h"

#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
#include "include/ports/SkTypeface_win.h"
#else
#include <unistd.h>
#include "include/ports/SkFontMgr_fontconfig.h"
#include "include/ports/SkFontScanner_FreeType.h"
#endif

namespace platform {

sk_sp<SkFontMgr> makeFontMgr() {
#ifdef _WIN32
    return SkFontMgr_New_DirectWrite();
#else
    return SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType());
#endif
}

sk_sp<SkTypeface> typeface(Face face, const sk_sp<SkFontMgr>& mgr) {
    auto match = [&](std::initializer_list<const char*> families, SkFontStyle style) -> sk_sp<SkTypeface> {
        for (const char* f : families) {
            if (auto tf = mgr->matchFamilyStyle(f, style)) return tf;
        }
        return mgr->legacyMakeTypeface(nullptr, style);
    };
    const SkFontStyle black(SkFontStyle::kBlack_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
    const SkFontStyle medium(SkFontStyle::kMedium_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
    switch (face) {
#ifdef _WIN32
        // Chrome's system-ui on Windows is Segoe UI; ui-monospace isn't
        // supported there, so the host field falls back to Consolas.
        case Face::Black: return match({"Segoe UI Black", "Segoe UI"}, black);
        case Face::Medium: return match({"Segoe UI Semibold", "Segoe UI"}, medium);
        case Face::Regular: return match({"Segoe UI"}, SkFontStyle::Normal());
        case Face::Bold: return match({"Segoe UI"}, SkFontStyle::Bold());
        case Face::UiMonoBold: return match({"Consolas"}, SkFontStyle::Bold());
        case Face::Courier: return match({"Courier New"}, SkFontStyle::Normal());
        case Face::Mono: return match({"Consolas"}, SkFontStyle::Normal());
#else
        case Face::Black: return match({"system-ui", "sans-serif"}, black);
        case Face::Medium: return match({"system-ui", "sans-serif"}, medium);
        case Face::Regular: return match({"system-ui", "sans-serif"}, SkFontStyle::Normal());
        case Face::Bold: return match({"system-ui", "sans-serif"}, SkFontStyle::Bold());
        case Face::UiMonoBold: return match({"monospace"}, SkFontStyle::Bold());
        case Face::Courier: return match({"Courier New", "Liberation Mono", "monospace"}, SkFontStyle::Normal());
        case Face::Mono: return match({"monospace"}, SkFontStyle::Normal());
#endif
    }
    return mgr->legacyMakeTypeface(nullptr, SkFontStyle::Normal());
}

void relaunch() {
#ifdef _WIN32
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
#else
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    if (fork() == 0) {
        setsid();
        execl(exe, exe, static_cast<char*>(nullptr));
        _exit(1);
    }
#endif
}

bool confirm(const std::string& message) {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
    };
    SDL_MessageBoxData data{};
    data.flags = SDL_MESSAGEBOX_INFORMATION;
    data.title = "PearLyrics";
    data.message = message.c_str();
    data.numbuttons = 2;
    data.buttons = buttons;
    int pressed = 0;
    SDL_ShowMessageBox(&data, &pressed);
    return pressed == 1;
}

void alert(const std::string& message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "PearLyrics", message.c_str(), nullptr);
}

} // namespace platform
