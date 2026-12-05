// The few things that differ per OS.
#pragma once

#include "include/core/SkFontMgr.h"
#include "include/core/SkTypeface.h"
#include "text.h"

#include <string>

namespace platform {

sk_sp<SkFontMgr> makeFontMgr();
sk_sp<SkTypeface> typeface(Face face, const sk_sp<SkFontMgr>& mgr);

// Starts a new copy of the app (for the GPU/VSync restart).
void relaunch();

// Native confirm() / alert() with the page's wording.
bool confirm(const std::string& message);
void alert(const std::string& message);

} // namespace platform
