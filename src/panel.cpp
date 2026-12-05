#include "panel.h"

#include "anim.h"
#include "app.h"
#include "core.h"
#include "jsutil.h"
#include "text.h"

#include "include/core/SkBlurTypes.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/effects/SkImageFilters.h"

#include <algorithm>
#include <cmath>
#include <regex>

namespace {

constexpr float PANEL_W = 290;     // content width
constexpr float PAD = 16;
constexpr float GAP = 10;
constexpr float LABEL_SIZE = 0.85f * 16;   // .control-group
constexpr float INPUT_SIZE = 13.333f;      // Chrome's form-control font
constexpr float SELECT_SIZE = 0.8f * 16;
constexpr float STATUS_SIZE = 0.72f * 16;

const SkColor LABEL_COLOR = SkColorSetRGB(0xb3, 0xb3, 0xb3);
const SkColor GLASS_BORDER = SkColorSetARGB(26, 255, 255, 255);
const SkColor FIELD_BG = SkColorSetARGB(128, 0, 0, 0);
const SkColor FIELD_FOCUS_BORDER = SkColorSetARGB(77, 255, 255, 255);

float normalLineHeight(Face f, float size) {
    SkFontMetrics m;
    text::font(f, size).getMetrics(&m);
    return -m.fAscent + m.fDescent + m.fLeading;
}

// Baseline for text vertically centered in a box of height h (CSS line box
// with line-height: normal).
float baselineIn(Face f, float size, float top, float h) {
    SkFontMetrics m;
    text::font(f, size).getMetrics(&m);
    float lh = -m.fAscent + m.fDescent + m.fLeading;
    return top + (h - lh) / 2 + m.fLeading / 2 - m.fAscent;
}

void drawText(SkCanvas* c, Face f, float size, const std::string& s, float x, float baseline, SkColor color) {
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(color);
    text::draw(c, f, size, s, x, baseline, p);
}

// HTML "valid floating-point number" — what an <input type=number> accepts as its value.
bool validNumber(const std::string& s) {
    static const std::regex re(R"(^-?(\d+(\.\d+)?|\.\d+)([eE][-+]?\d+)?$)");
    return std::regex_match(s, re);
}

int decimalsOf(double v) {
    std::string s = jsString(v);
    auto dot = s.find('.');
    return dot == std::string::npos ? 0 : static_cast<int>(s.size() - dot - 1);
}

size_t prevChar(const std::string& s, size_t i) {
    if (i == 0) return 0;
    i--;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) i--;
    return i;
}
size_t nextChar(const std::string& s, size_t i) {
    if (i >= s.size()) return s.size();
    i++;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) i++;
    return i;
}

} // namespace

Panel::Panel(App& app, SDL_Window* window) : app_(app), window_(window) {
    auto num = [](const std::string& t, double step, double mn, double mx) {
        Field f;
        f.text = t;
        f.number = true;
        f.step = step;
        f.min = mn;
        f.max = mx;
        f.face = Face::Bold;
        f.fontSize = INPUT_SIZE;
        f.caret = f.anchor = t.size();
        return f;
    };
    Field host;
    host.text = app.hostText;
    host.face = Face::UiMonoBold;
    host.fontSize = 0.8f * 16;
    host.caret = host.anchor = host.text.size();
    fields_[Host] = host;
    fields_[Port] = num(app.portText, 1, 1, 65535);
    fields_[Port].center = true;
    fields_[Lead] = num(app.leadText, 0.1, -3, 5);
    fields_[MaxLine] = num(app.maxLineText, 0.5, 0, 60);
    fields_[NoteDelay] = num(app.noteDelayText, 0.5, 0, 60);
    fields_[EndEarly] = num(app.endEarlyText, 0.001, 0, 30);
}

// ===================================================================== state

bool Panel::checkValue(Id id) const {
    switch (id) {
        case NoLyricsNote: return app_.noLyricsNote;
        case HoldLine: return app_.holdLine;
        case Comma: return app_.commaBreak;
        case Uptempo: return app_.uptempo;
        case Gpu: return app_.gpuToggle;
        case Vsync: return app_.vsyncToggle;
        case Debug: return app_.debug;
        default: return false;
    }
}

void Panel::setCheck(Id id, bool on) {
    switch (id) {
        case NoLyricsNote: app_.onNoLyricsNote(on); break;
        case HoldLine: app_.onHoldLine(on); break;
        case Comma: app_.onCommaBreak(on); break;
        case Uptempo: app_.onUptempo(on); break;
        case Gpu: app_.onRenderToggle("gpuAcceleration", on); break;
        case Vsync: app_.onRenderToggle("vsync", on); break;
        case Debug: app_.onDebug(on); break;
        default: break;
    }
}

Panel::SelectDef Panel::selectDef(Id id) const {
    SelectDef d;
    if (id == Mode) {
        d.options = {{"word-by-word", "Word by Word"}, {"build-up", "Build-Up"}, {"instagram", "Instagram Block"}};
        d.value = app_.lyricMode;
    } else if (id == Theme) {
        d.options = {{"melancholic", "Melancholic"}, {"vivid", "Vivid"}};
        d.value = app_.lyricTheme;
    } else if (id == AudioSource) {
        for (auto& o : app_.audioOptions) d.options.push_back({o.value, o.label});
        d.value = app_.audioSource;
    }
    return d;
}

void Panel::chooseOption(Id id, const std::string& value) {
    if (selectDef(id).value == value) return;
    if (id == Mode) app_.onLyricMode(value);
    else if (id == Theme) app_.onLyricTheme(value);
    else if (id == AudioSource) app_.onAudioSource(value);
}

void Panel::fieldChanged(Id id) {
    Field& f = fields_[id];
    // type=number's .value is "" while the text isn't a valid number.
    std::string value = f.number && !validNumber(f.text) ? "" : f.text;
    switch (id) {
        case Host: app_.onHostInput(value); break;
        case Port: app_.onPortInput(value); break;
        case Lead: app_.onLeadInput(value); break;
        case MaxLine: app_.onMaxLineInput(value); break;
        case NoteDelay: app_.onNoteDelayInput(value); break;
        case EndEarly: app_.onEndEarlyInput(value); break;
        default: break;
    }
}

void Panel::stepNumber(Id id, int dir) {
    Field& f = fields_[id];
    // stepUp/stepDown: snap to the step grid from min, then clamp.
    double base = f.min > -1e299 ? f.min : 0;
    double v = validNumber(f.text) ? jsParseFloat(f.text) : 0;
    double n = (v - base) / f.step;
    double rn = std::round(n);
    bool aligned = std::fabs(n - rn) < 1e-9;
    double target;
    if (aligned) target = base + (rn + dir) * f.step;
    else target = base + (dir > 0 ? std::ceil(n) : std::floor(n)) * f.step;
    target = std::clamp(target, f.min, f.max);
    int decimals = std::max(decimalsOf(f.step), decimalsOf(base));
    double scale = std::pow(10.0, decimals);
    target = std::round(target * scale) / scale;
    f.text = jsString(target);
    f.caret = f.anchor = f.text.size();
    fieldChanged(id);
}

bool Panel::focusable(Id id) const {
    switch (id) {
        case NoteDelay: return !app_.holdLine;
        case Sideways: return app_.lyricMode == "instagram";
        case AudioSource: return app_.uptempo;
        case Gpu:
        case Vsync: return app_.renderSettingsShown;
        case Host: case Port: case Lead: case MaxLine: case EndEarly: case NoLyricsNote: case HoldLine:
        case Mode: case Comma: case Theme: case Uptempo: case Debug: return true;
        default: return false;
    }
}

std::vector<Panel::Id> Panel::tabOrder() const {
    std::vector<Id> all = {Host, Port, Lead, MaxLine, NoteDelay, EndEarly, NoLyricsNote, HoldLine, Mode, Sideways,
                           Comma, Theme, Uptempo, AudioSource, Gpu, Vsync, Debug};
    std::vector<Id> out;
    for (Id id : all) if (focusable(id)) out.push_back(id);
    return out;
}

void Panel::focus(Id id, bool keyboard) {
    if (focus_ != id) {
        focus_ = id;
        caretBlinkStart_ = nowMs();
        if (fields_.count(id)) {
            Field& f = fields_[id];
            if (keyboard) {
                f.anchor = 0; // tabbing into a field selects its text
                f.caret = f.text.size();
            }
        }
    }
    keyboardFocus_ = keyboard;
    if (fields_.count(id)) {
        SDL_StartTextInput(window_);
    } else {
        SDL_StopTextInput(window_);
    }
}

bool Panel::editingText() const { return fields_.count(focus_) > 0; }

void Panel::openFile(Id id) {
    struct Ctx {
        Panel* panel;
        Id id;
    };
    auto* ctx = new Ctx{this, id};
    static const SDL_DialogFileFilter lrcFilters[] = {{"Lyrics (.lrc)", "lrc;txt"}, {"All files", "*"}};
    static const SDL_DialogFileFilter imgFilters[] = {{"Images", "png;jpg;jpeg;gif;webp;bmp;ico;wbmp"},
                                                      {"All files", "*"}};
    auto cb = [](void* user, const char* const* files, int) {
        auto* c = static_cast<Ctx*>(user);
        std::string path = files && files[0] ? files[0] : "";
        Panel* p = c->panel;
        Id which = c->id;
        delete c;
        if (path.empty()) return;
        postToMain([p, which, path] {
            if (which == ManualLrc) p->app_.onManualLrcFile(path);
            else p->app_.onBackgroundFile(path);
        });
    };
    if (id == ManualLrc) SDL_ShowOpenFileDialog(cb, ctx, window_, lrcFilters, 2, nullptr, false);
    else SDL_ShowOpenFileDialog(cb, ctx, window_, imgFilters, 2, nullptr, false);
}

float Panel::sliderValueFromX(float x) const {
    for (auto& it : items_) {
        if (it.id == Sideways && it.kind == Kind::Range) {
            float thumb = 16;
            float t = (x - it.rect.left() - thumb / 2) / (it.rect.width() - thumb);
            return std::clamp(t, 0.f, 1.f) * 100;
        }
    }
    return static_cast<float>(app_.sidewaysPercent);
}

void Panel::setSlider(int value, bool commit) {
    value = std::clamp(static_cast<int>(std::round(value / 5.0) * 5), 0, 100);
    if (value != app_.sidewaysPercent) app_.onSidewaysInput(value);
    if (commit) app_.onSidewaysChange();
}

void Panel::activate(Id id) {
    switch (id) {
        case NoLyricsNote: case HoldLine: case Comma: case Uptempo: case Gpu: case Vsync: case Debug:
            setCheck(id, !checkValue(id));
            break;
        case Mode: case Theme: case AudioSource:
            openSelect_ = openSelect_ == id ? None : id;
            popupHover_ = -1;
            break;
        case ManualLrc: case Background:
            openFile(id);
            break;
        default: break;
    }
}

// ===================================================================== input

const Panel::Item* Panel::hit(float x, float y) const {
    if (hidden_) return nullptr;
    // Topmost first: controls were pushed after the background.
    for (auto it = items_.rbegin(); it != items_.rend(); ++it)
        if (it->rect.contains(x, y)) return &*it;
    return nullptr;
}

size_t Panel::caretFromX(Id id, float x) const {
    auto fit = fields_.find(id);
    if (fit == fields_.end()) return 0;
    const Field& f = fit->second;
    float left = 0;
    for (auto& it : items_) if (it.id == id && it.kind != Kind::Label) left = it.rect.left() + 9;
    float textW = text::width(f.face, f.fontSize, f.text);
    float originX = left - f.scroll;
    if (f.center) {
        float boxW = 0;
        for (auto& it : items_) if (it.id == id && it.kind != Kind::Label) boxW = it.rect.width() - 18;
        originX = left + std::max(0.f, (boxW - textW) / 2);
    }
    size_t best = 0;
    float bestD = 1e9;
    for (size_t i = 0;; i = nextChar(f.text, i)) {
        float cx = originX + text::width(f.face, f.fontSize, f.text.substr(0, i));
        float d = std::fabs(cx - x);
        if (d < bestD) {
            bestD = d;
            best = i;
        }
        if (i >= f.text.size()) break;
    }
    return best;
}

void Panel::mouseMove(float x, float y) {
    mx_ = x;
    my_ = y;
    const Item* h = hit(x, y);
    Id now = h ? h->id : None;
    if (now != hover_) {
        hover_ = now;
        hoverSince_ = nowMs();
        tipX_ = x;
        tipY_ = y;
    }
    if (openSelect_ != None) {
        popupHover_ = -1;
        for (size_t i = 0; i < popupRows_.size(); i++)
            if (popupRows_[i].contains(x, y)) popupHover_ = static_cast<int>(i);
    }
    if (draggingSlider_) setSlider(static_cast<int>(sliderValueFromX(x)), false);
    if (draggingText_ && fields_.count(focus_)) {
        fields_[focus_].caret = caretFromX(focus_, x);
    }
}

bool Panel::mouseDown(float x, float y, int clicks) {
    if (openSelect_ != None) {
        auto def = selectDef(openSelect_);
        Id sel = openSelect_;
        openSelect_ = None;
        for (size_t i = 0; i < popupRows_.size(); i++) {
            if (popupRows_[i].contains(x, y) && i < def.options.size()) {
                chooseOption(sel, def.options[i].first);
                return true;
            }
        }
        if (popupRect_.contains(x, y)) return true;
        // A click elsewhere just closes the menu.
        const Item* h = hit(x, y);
        if (h && h->id == sel) return true;
    }
    const Item* h = hit(x, y);
    if (!h) {
        focus(None, false); // clicking the page blurs the focused control
        return false;
    }
    Id id = h->kind == Kind::Label ? h->target : h->id;
    if (h->disabled) return true;
    pressed_ = id;
    switch (h->kind) {
        case Kind::Background:
        case Kind::Pre:
            focus(None, false);
            break;
        case Kind::Label:
            if (id == None) {
                focus(None, false);
            } else if (fields_.count(id)) {
                focus(id, false);
            } else if (id == ManualLrc || id == Background) {
                focus(None, false);
                activate(id);
            } else {
                focus(id, false);
                activate(id);
            }
            break;
        case Kind::Text:
        case Kind::Number: {
            focus(id, false);
            Field& f = fields_[id];
            // Spin buttons of a hovered number field (right 15px).
            if (f.number && x > h->rect.right() - 16) {
                stepNumber(id, y < h->rect.centerY() ? 1 : -1);
                break;
            }
            size_t pos = caretFromX(id, x);
            if (clicks >= 2) {
                f.anchor = 0;
                f.caret = f.text.size();
            } else {
                f.caret = pos;
                if (!(SDL_GetModState() & SDL_KMOD_SHIFT)) f.anchor = pos;
                draggingText_ = true;
            }
            caretBlinkStart_ = nowMs();
            break;
        }
        case Kind::Check:
        case Kind::Select:
            focus(id, false);
            activate(id);
            break;
        case Kind::Range:
            focus(id, false);
            draggingSlider_ = true;
            setSlider(static_cast<int>(sliderValueFromX(x)), false);
            break;
        case Kind::File:
            focus(None, false);
            activate(id);
            break;
    }
    return true;
}

void Panel::mouseUp(float, float) {
    if (draggingSlider_) setSlider(app_.sidewaysPercent, true);
    draggingSlider_ = false;
    draggingText_ = false;
    pressed_ = None;
}

bool Panel::wheel(float x, float y, float dy) {
    const Item* h = hit(x, y);
    if (!h) return false;
    if (h->id == DebugPre) {
        debugScroll_ = std::clamp(debugScroll_ - dy * 40, 0.f, debugMaxScroll_);
    }
    return true;
}

void Panel::keyDown(SDL_Keycode key, SDL_Keymod mod) {
    bool cmd = (mod & SDL_KMOD_GUI) || (mod & SDL_KMOD_CTRL);
    bool shift = mod & SDL_KMOD_SHIFT;

    if (openSelect_ != None) {
        auto def = selectDef(openSelect_);
        int n = static_cast<int>(def.options.size());
        if (key == SDLK_ESCAPE) openSelect_ = None;
        else if (key == SDLK_DOWN) popupHover_ = std::min(n - 1, popupHover_ + 1);
        else if (key == SDLK_UP) popupHover_ = std::max(0, popupHover_ - 1);
        else if ((key == SDLK_RETURN || key == SDLK_SPACE || key == SDLK_KP_ENTER) && popupHover_ >= 0) {
            Id sel = openSelect_;
            openSelect_ = None;
            chooseOption(sel, def.options[static_cast<size_t>(popupHover_)].first);
        }
        return;
    }

    if (key == SDLK_TAB) {
        auto order = tabOrder();
        if (order.empty()) return;
        auto it = std::find(order.begin(), order.end(), focus_);
        size_t i;
        if (it == order.end()) i = shift ? order.size() - 1 : 0;
        else i = shift ? (it == order.begin() ? order.size() - 1 : static_cast<size_t>(it - order.begin()) - 1)
                       : (static_cast<size_t>(it - order.begin()) + 1) % order.size();
        focus(order[i], true);
        return;
    }

    // Space toggles the panel unless a form control has focus (the page's
    // keydown handler bails out for INPUT and SELECT).
    if (key == SDLK_SPACE && focus_ == None) {
        hidden_ = !hidden_;
        toggledAt = nowMs();
        if (hidden_) openSelect_ = None;
        return;
    }
    if (focus_ == None) return;

    if (fields_.count(focus_)) {
        Field& f = fields_[focus_];
        size_t lo = std::min(f.caret, f.anchor), hi = std::max(f.caret, f.anchor);
        auto eraseSel = [&] {
            f.text.erase(lo, hi - lo);
            f.caret = f.anchor = lo;
        };
        caretBlinkStart_ = nowMs();
        if (cmd && key == SDLK_A) {
            f.anchor = 0;
            f.caret = f.text.size();
        } else if (cmd && (key == SDLK_C || key == SDLK_X)) {
            if (hi > lo) {
                SDL_SetClipboardText(f.text.substr(lo, hi - lo).c_str());
                if (key == SDLK_X) {
                    eraseSel();
                    fieldChanged(focus_);
                }
            }
        } else if (cmd && key == SDLK_V) {
            if (char* clip = SDL_GetClipboardText()) {
                textInput(clip);
                SDL_free(clip);
            }
        } else if (key == SDLK_BACKSPACE || key == SDLK_DELETE) {
            if (hi > lo) eraseSel();
            else if (key == SDLK_BACKSPACE && f.caret > 0) {
                size_t p = cmd ? 0 : prevChar(f.text, f.caret);
                f.text.erase(p, f.caret - p);
                f.caret = f.anchor = p;
            } else if (key == SDLK_DELETE && f.caret < f.text.size()) {
                f.text.erase(f.caret, nextChar(f.text, f.caret) - f.caret);
                f.anchor = f.caret;
            } else {
                return;
            }
            fieldChanged(focus_);
        } else if (key == SDLK_LEFT || key == SDLK_RIGHT) {
            size_t p;
            if (!shift && hi > lo) p = key == SDLK_LEFT ? lo : hi;
            else if (cmd || (mod & SDL_KMOD_ALT)) p = key == SDLK_LEFT ? 0 : f.text.size();
            else p = key == SDLK_LEFT ? prevChar(f.text, f.caret) : nextChar(f.text, f.caret);
            f.caret = p;
            if (!shift) f.anchor = p;
        } else if (key == SDLK_HOME || key == SDLK_END) {
            f.caret = key == SDLK_HOME ? 0 : f.text.size();
            if (!shift) f.anchor = f.caret;
        } else if ((key == SDLK_UP || key == SDLK_DOWN) && f.number) {
            stepNumber(focus_, key == SDLK_UP ? 1 : -1);
        } else if (key == SDLK_ESCAPE) {
            focus(None, false);
        }
        return;
    }

    switch (focus_) {
        case NoLyricsNote: case HoldLine: case Comma: case Uptempo: case Gpu: case Vsync: case Debug:
            if (key == SDLK_SPACE) activate(focus_);
            break;
        case Mode: case Theme: case AudioSource: {
            auto def = selectDef(focus_);
            int n = static_cast<int>(def.options.size());
            int cur = 0;
            for (int i = 0; i < n; i++) if (def.options[static_cast<size_t>(i)].first == def.value) cur = i;
            if (key == SDLK_SPACE || key == SDLK_RETURN) {
                openSelect_ = focus_;
                popupHover_ = cur;
            } else if ((key == SDLK_DOWN || key == SDLK_UP) && n) {
                int next = std::clamp(cur + (key == SDLK_DOWN ? 1 : -1), 0, n - 1);
                chooseOption(focus_, def.options[static_cast<size_t>(next)].first);
            }
            break;
        }
        case Sideways:
            if (key == SDLK_RIGHT || key == SDLK_UP) setSlider(app_.sidewaysPercent + 5, true);
            else if (key == SDLK_LEFT || key == SDLK_DOWN) setSlider(app_.sidewaysPercent - 5, true);
            else if (key == SDLK_HOME) setSlider(0, true);
            else if (key == SDLK_END) setSlider(100, true);
            break;
        default: break;
    }
}

void Panel::textInput(const char* utf8) {
    if (!fields_.count(focus_)) return;
    Field& f = fields_[focus_];
    std::string in = utf8;
    if (f.number) {
        // Chrome only lets number-ish characters into type=number.
        std::string kept;
        for (char ch : in)
            if (isdigit(static_cast<unsigned char>(ch)) || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E' || ch == ',')
                kept += ch;
        in = kept;
    } else {
        in.erase(std::remove(in.begin(), in.end(), '\n'), in.end());
        in.erase(std::remove(in.begin(), in.end(), '\r'), in.end());
    }
    if (in.empty()) return;
    size_t lo = std::min(f.caret, f.anchor), hi = std::max(f.caret, f.anchor);
    f.text.replace(lo, hi - lo, in);
    f.caret = f.anchor = lo + in.size();
    caretBlinkStart_ = nowMs();
    fieldChanged(focus_);
}

SDL_SystemCursor Panel::cursor() const {
    if (hidden_) return SDL_SYSTEM_CURSOR_DEFAULT;
    if (openSelect_ != None && popupRect_.contains(mx_, my_)) return SDL_SYSTEM_CURSOR_DEFAULT;
    const Item* h = hit(mx_, my_);
    if (!h) return SDL_SYSTEM_CURSOR_DEFAULT;
    switch (h->kind) {
        case Kind::Text:
        case Kind::Number:
            if (h->disabled) return SDL_SYSTEM_CURSOR_DEFAULT;
            if (h->kind == Kind::Number && mx_ > h->rect.right() - 16) return SDL_SYSTEM_CURSOR_DEFAULT;
            return SDL_SYSTEM_CURSOR_TEXT;
        case Kind::Select:
        case Kind::Range:
        case Kind::File: return SDL_SYSTEM_CURSOR_POINTER;
        case Kind::Label:
            if (h->target == ManualLrc || h->target == Background) return SDL_SYSTEM_CURSOR_POINTER;
            return SDL_SYSTEM_CURSOR_DEFAULT;
        default: return SDL_SYSTEM_CURSOR_DEFAULT;
    }
}

// ====================================================================== draw

void Panel::draw(SkCanvas* c, double now, float W, float) {
    (void)W;
    // .controls-panel--hidden: opacity 0, translateY(-10px), 0.22s ease.
    double p = progressOnce(now, toggledAt, 220);
    double e = ease::Ease(std::max(0.0, p));
    float visible = static_cast<float>(hidden_ ? 1 - e : (toggledAt < 0 ? 1 : e));
    if (p >= 1 || toggledAt < 0) visible = hidden_ ? 0 : 1;
    if (visible <= 0.001f) {
        items_.clear();
        return;
    }
    float slide = -10 * (1 - visible);
    c->save();
    c->translate(0, slide);
    bool layer = visible < 0.999f;
    if (layer) {
        SkPaint lp;
        lp.setAlphaf(visible);
        c->saveLayer(nullptr, &lp);
    }
    layoutAndDraw(c, now, true);
    if (layer) c->restore();
    c->restore();
    if (hidden_) items_.clear(); // pointer-events: none right away
}

void Panel::layoutAndDraw(SkCanvas* c, double now, bool) {
    int winW = 0, winH = 0;
    SDL_GetWindowSize(window_, &winW, &winH);
    float W = static_cast<float>(winW);
    float panelOuterW = PANEL_W + 2 * PAD + 2;
    float left = W - 20 - panelOuterW;
    float top = 20;
    float x0 = left + 1 + PAD;
    float cw = PANEL_W;

    std::vector<Item> items;
    struct Deferred {
        std::function<void()> fn;
    };
    std::vector<std::function<void()>> drawOps;

    float labelH = normalLineHeight(Face::Medium, LABEL_SIZE);
    float inputLH = normalLineHeight(Face::Bold, INPUT_SIZE);
    float inputH = inputLH + 10 + 2;
    float selectH = normalLineHeight(Face::Bold, SELECT_SIZE) + 10 + 2;
    float y = top + 1 + PAD;
    bool first = true;
    auto advance = [&](float h, float marginTop = 0) {
        if (!first) y += GAP;
        first = false;
        y += marginTop;
        float t = y;
        y += h;
        return t;
    };

    auto label = [&](const std::string& s, float rowTop, float rowH, Id target, const std::string& tip,
                     bool disabled = false) {
        float w = text::width(Face::Medium, LABEL_SIZE, s);
        float ly = rowTop + (rowH - labelH) / 2;
        items.push_back({PanelBg, Kind::Label, SkRect::MakeXYWH(x0, ly, w, labelH), target, tip, disabled});
        drawOps.push_back([=] {
            drawText(c, Face::Medium, LABEL_SIZE, s, x0, baselineIn(Face::Medium, LABEL_SIZE, ly, labelH),
                     LABEL_COLOR);
        });
    };

    auto field = [&](Id id, const std::string& lbl, float contentW, const std::string& tip, bool disabled = false) {
        Field& f = fields_[id];
        float h = normalLineHeight(f.face, f.fontSize) + 12;
        h = std::max(h, inputH - (f.face == Face::UiMonoBold ? 0.5f : 0));
        float rowH = std::max(labelH, h);
        float rowTop = advance(rowH);
        label(lbl, rowTop, rowH, id, tip, disabled);
        float w = contentW + 16 + 2;
        SkRect r = SkRect::MakeXYWH(x0 + cw - w, rowTop + (rowH - h) / 2, w, h);
        items.push_back({id, f.number ? Kind::Number : Kind::Text, r, None, "", disabled});
        bool focused = focus_ == id;
        bool hovered = hover_ == id || focused;
        drawOps.push_back([=, this, &f] {
            SkRRect rr = SkRRect::MakeRectXY(r, 6, 6);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(FIELD_BG);
            c->drawRRect(rr, bg);
            SkPaint border;
            border.setAntiAlias(true);
            border.setStyle(SkPaint::kStroke_Style);
            border.setColor(focused ? FIELD_FOCUS_BORDER : GLASS_BORDER);
            c->drawRRect(rr.makeOffset(0, 0), border);
            SkRect inner = SkRect::MakeLTRB(r.left() + 9, r.top() + 6, r.right() - 9, r.bottom() - 6);
            float spin = (f.number && hovered && !disabled) ? 15 : 0;
            SkRect clip = SkRect::MakeLTRB(inner.left(), r.top() + 1, inner.right() - spin, r.bottom() - 1);
            SkColor col = disabled ? SkColorSetARGB(255, 0x6d, 0x6d, 0x6d) : SK_ColorWHITE;
            float textW = text::width(f.face, f.fontSize, f.text);
            // Keep the caret in view.
            float caretX = text::width(f.face, f.fontSize, f.text.substr(0, f.caret));
            float viewW = clip.width();
            if (caretX - f.scroll > viewW) f.scroll = caretX - viewW + 1;
            if (caretX - f.scroll < 0) f.scroll = caretX;
            if (textW <= viewW) f.scroll = 0;
            float originX = inner.left() - f.scroll;
            if (f.center) originX = inner.left() + std::max(0.f, (inner.width() - spin - textW) / 2);
            float base = baselineIn(f.face, f.fontSize, inner.top(), inner.height());
            c->save();
            c->clipRect(clip);
            if (focused && f.caret != f.anchor) {
                size_t lo = std::min(f.caret, f.anchor), hi = std::max(f.caret, f.anchor);
                float sx = originX + text::width(f.face, f.fontSize, f.text.substr(0, lo));
                float ex = originX + text::width(f.face, f.fontSize, f.text.substr(0, hi));
                SkPaint sel;
                sel.setColor(SkColorSetARGB(255, 0x3d, 0x5a, 0x8a));
                c->drawRect(SkRect::MakeLTRB(sx, inner.top() - 1, ex, inner.bottom() + 1), sel);
            }
            drawText(c, f.face, f.fontSize, f.text, originX, base, col);
            if (focused && f.caret == f.anchor && std::fmod(now - caretBlinkStart_, 1000) < 500) {
                SkPaint cp;
                cp.setColor(SK_ColorWHITE);
                float cx = originX + caretX;
                c->drawRect(SkRect::MakeXYWH(std::round(cx), inner.top() - 1, 1, inner.height() + 2), cp);
            }
            c->restore();
            if (spin > 0) {
                // Chrome's inner spin button: two small arrows on the right.
                SkPaint ap;
                ap.setAntiAlias(true);
                ap.setColor(SkColorSetARGB(200, 255, 255, 255));
                float ax = r.right() - 9, cy = r.centerY();
                SkPathBuilder up, dn;
                up.moveTo(ax - 3.5f, cy - 2.5f);
                up.lineTo(ax + 3.5f, cy - 2.5f);
                up.lineTo(ax, cy - 7);
                up.close();
                dn.moveTo(ax - 3.5f, cy + 2.5f);
                dn.lineTo(ax + 3.5f, cy + 2.5f);
                dn.lineTo(ax, cy + 7);
                dn.close();
                c->drawPath(up.detach(), ap);
                c->drawPath(dn.detach(), ap);
            }
        });
    };

    auto checkbox = [&](Id id, const std::string& lbl, const std::string& tip, bool hasFor = true) {
        float boxH = 13 + 6;
        float rowH = std::max(labelH, boxH);
        float rowTop = advance(rowH);
        label(lbl, rowTop, rowH, hasFor ? id : None, tip);
        SkRect box = SkRect::MakeXYWH(x0 + cw - 3 - 13, rowTop + (rowH - 13) / 2, 13, 13);
        items.push_back({id, Kind::Check, box.makeOutset(3, 3), None, ""});
        bool on = checkValue(id);
        bool hovered = hover_ == id;
        bool ring = focus_ == id && keyboardFocus_;
        drawOps.push_back([=] {
            // Chrome's light-scheme checkbox.
            SkRRect rr = SkRRect::MakeRectXY(box, 2, 2);
            SkPaint p;
            p.setAntiAlias(true);
            if (on) {
                p.setColor(hovered ? SkColorSetRGB(0x00, 0x5c, 0xc8) : SkColorSetRGB(0x00, 0x75, 0xff));
                c->drawRRect(rr, p);
                SkPaint ck;
                ck.setAntiAlias(true);
                ck.setColor(SK_ColorWHITE);
                ck.setStyle(SkPaint::kStroke_Style);
                ck.setStrokeWidth(2);
                ck.setStrokeCap(SkPaint::kRound_Cap);
                ck.setStrokeJoin(SkPaint::kRound_Join);
                SkPathBuilder pb;
                pb.moveTo(box.left() + 3, box.top() + 6.8f);
                pb.lineTo(box.left() + 5.5f, box.top() + 9.3f);
                pb.lineTo(box.left() + 10, box.top() + 3.8f);
                c->drawPath(pb.detach(), ck);
            } else {
                p.setColor(SK_ColorWHITE);
                c->drawRRect(rr, p);
                SkPaint b;
                b.setAntiAlias(true);
                b.setStyle(SkPaint::kStroke_Style);
                b.setColor(hovered ? SkColorSetRGB(0x4f, 0x4f, 0x4f) : SkColorSetRGB(0x76, 0x76, 0x76));
                c->drawRRect(rr.makeOffset(0, 0), b);
            }
            if (ring) {
                SkPaint fr;
                fr.setAntiAlias(true);
                fr.setStyle(SkPaint::kStroke_Style);
                fr.setStrokeWidth(2);
                fr.setColor(SkColorSetRGB(0x10, 0x10, 0x10));
                c->drawRRect(SkRRect::MakeRectXY(box.makeOutset(2, 2), 4, 4), fr);
                fr.setColor(SK_ColorWHITE);
                fr.setStrokeWidth(1);
                c->drawRRect(SkRRect::MakeRectXY(box.makeOutset(3.5f, 3.5f), 5, 5), fr);
            }
        });
    };

    auto select = [&](Id id, const std::string& lbl, const std::string& tip, float maxW = 0) {
        SelectDef def = selectDef(id);
        float widest = 0;
        for (auto& o : def.options) widest = std::max(widest, text::width(Face::Bold, SELECT_SIZE, o.second));
        // Chrome: padding 8 + border 1 each side, then the arrow's ~16px.
        float arrowArea = 16;
        float w = std::ceil(widest) + 18 + arrowArea;
        if (maxW > 0) w = std::min(w, maxW + 18);
        float rowH = std::max(labelH, selectH);
        float rowTop = advance(rowH);
        label(lbl, rowTop, rowH, id, tip);
        SkRect r = SkRect::MakeXYWH(x0 + cw - w, rowTop + (rowH - selectH) / 2, w, selectH);
        items.push_back({id, Kind::Select, r, None, ""});
        std::string current;
        for (auto& o : def.options) if (o.first == def.value) current = o.second;
        bool focused = focus_ == id;
        drawOps.push_back([=] {
            SkRRect rr = SkRRect::MakeRectXY(r, 6, 6);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(FIELD_BG);
            c->drawRRect(rr, bg);
            SkPaint border;
            border.setAntiAlias(true);
            border.setStyle(SkPaint::kStroke_Style);
            border.setColor(focused ? FIELD_FOCUS_BORDER : GLASS_BORDER);
            c->drawRRect(rr, border);
            float textRight = r.right() - 9 - arrowArea;
            std::string shown = current;
            float avail = textRight - (r.left() + 9);
            if (text::width(Face::Bold, SELECT_SIZE, shown) > avail + 0.5f) {
                // text-overflow: ellipsis
                std::string s = shown;
                while (!s.empty() && text::width(Face::Bold, SELECT_SIZE, s + "…") > avail) {
                    s.pop_back();
                    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
                }
                shown = s + "…";
            }
            drawText(c, Face::Bold, SELECT_SIZE, shown, r.left() + 9,
                     baselineIn(Face::Bold, SELECT_SIZE, r.top() + 6, r.height() - 12), SK_ColorWHITE);
            SkPaint ap;
            ap.setAntiAlias(true);
            ap.setStyle(SkPaint::kStroke_Style);
            ap.setStrokeWidth(1.5f);
            ap.setStrokeCap(SkPaint::kRound_Cap);
            ap.setStrokeJoin(SkPaint::kRound_Join);
            ap.setColor(SK_ColorWHITE);
            float ax = r.right() - 9 - 4, ay = r.centerY();
            SkPathBuilder pb;
            pb.moveTo(ax - 3.5f, ay - 1.75f);
            pb.lineTo(ax, ay + 1.75f);
            pb.lineTo(ax + 3.5f, ay - 1.75f);
            c->drawPath(pb.detach(), ap);
        });
    };

    auto divider = [&] {
        float t = advance(1, 2);
        y += 2;
        drawOps.push_back([=] {
            SkPaint p;
            p.setColor(GLASS_BORDER);
            c->drawRect(SkRect::MakeXYWH(x0, t, cw, 1), p);
        });
    };

    auto status = [&](const std::string& s, SkColor color, float marginTop = 0) {
        float lh = STATUS_SIZE * 1.35f;
        auto lines = text::wrap(Face::Regular, STATUS_SIZE, s, cw);
        float h = lh * static_cast<float>(lines.size());
        float t = advance(h, marginTop);
        drawOps.push_back([=] {
            float yy = t;
            for (auto& l : lines) {
                drawText(c, Face::Regular, STATUS_SIZE, l, x0, baselineIn(Face::Regular, STATUS_SIZE, yy, lh) , color);
                yy += lh;
            }
        });
    };

    auto fileButton = [&](Id id, const std::string& lbl, const std::string& tip) {
        float h = labelH + 12 + 2;
        float t = advance(h);
        SkRect r = SkRect::MakeXYWH(x0, t, cw, h);
        items.push_back({id, Kind::File, r, None, tip});
        bool hovered = hover_ == id;
        drawOps.push_back([=] {
            SkRRect rr = SkRRect::MakeRectXY(r, 6, 6);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(SkColorSetARGB(hovered ? 31 : 15, 255, 255, 255));
            c->drawRRect(rr, bg);
            SkPaint border;
            border.setAntiAlias(true);
            border.setStyle(SkPaint::kStroke_Style);
            border.setColor(GLASS_BORDER);
            c->drawRRect(rr, border);
            float w = text::width(Face::Medium, LABEL_SIZE, lbl);
            drawText(c, Face::Medium, LABEL_SIZE, lbl, r.centerX() - w / 2,
                     baselineIn(Face::Medium, LABEL_SIZE, r.top() + 7, labelH), LABEL_COLOR);
        });
    };

    // ---------------------------------------------------------------- rows
    field(Host, "API Host:", 118, "");
    field(Port, "API Port:", 80, "");
    field(Lead, "Lead (s):", 58, "Positive = lyrics earlier");
    field(MaxLine, "Max Line (s):", 58,
          "Longest a lyric line stays on screen before the music note takes over. 0 = no limit");
    {
        // Note Delay greys out (opacity .4) under Hold Until Next Line.
        size_t opsBefore = drawOps.size();
        bool disabled = app_.holdLine;
        field(NoteDelay, "Note Delay (s):", 58,
              "Seconds the text stays up after a line is done (its words finished, or Max Line ran out) before the "
              "music note replaces it. 0 = right away. Not used with Hold Until Next Line",
              disabled);
        if (disabled) {
            std::vector<std::function<void()>> ops(drawOps.begin() + static_cast<long>(opsBefore), drawOps.end());
            drawOps.resize(opsBefore);
            drawOps.push_back([=] {
                SkPaint lp;
                lp.setAlphaf(0.4f);
                c->saveLayer(nullptr, &lp);
                for (auto& op : ops) op();
                c->restore();
            });
            if (focus_ == NoteDelay) focus_ = None;
        }
    }
    field(EndEarly, "End Early (s):", 72,
          "Ends each line this many seconds before its time is up: the words play faster and the text fades out "
          "before the next line. 0 = off");
    checkbox(NoLyricsNote, "Note When No Lyrics",
             "Show the music note instead of a text message while lyrics are searched for or when a track has none");
    {
        SkColor col = app_.lyricsStatus == "found"  ? SkColorSetRGB(0x7f, 0xd9, 0x9a)
                      : app_.lyricsStatus == "none" ? SkColorSetRGB(0xff, 0x8a, 0x8a)
                                                     : SkColorSetRGB(0x8a, 0x8a, 0x8a);
        status(app_.lyricsStatusText(), col, -4);
    }
    fileButton(ManualLrc, "Manual Lyrics (.lrc)",
               "Load a synced .lrc file and use its lyrics for the current track instead of searching online");
    checkbox(HoldLine, "Hold Until Next Line",
             "When a line's time runs out, keep its text on screen until the next line instead of showing the music "
             "note");
    divider();
    select(Mode, "Lyric Mode:", "");
    if (app_.lyricMode == "instagram") {
        float valueW = std::max(34.f, text::width(Face::Bold, LABEL_SIZE, std::to_string(app_.sidewaysPercent) + "%"));
        float sliderW = 110 + 4;
        float sliderH = 16 + 4;
        float rowH = std::max(labelH, sliderH);
        float rowTop = advance(rowH);
        label("Sideways Text:", rowTop, rowH, Sideways, "How often an Instagram Block line runs one row sideways along its edge");
        float valueX = x0 + cw - valueW;
        SkRect sr = SkRect::MakeXYWH(valueX - 8 - sliderW + 2, rowTop + (rowH - 16) / 2, 110, 16);
        items.push_back({Sideways, Kind::Range, sr, None, ""});
        int v = app_.sidewaysPercent;
        bool ring = focus_ == Sideways && keyboardFocus_;
        drawOps.push_back([=] {
            float t = v / 100.f;
            float thumbR = 8;
            float trackL = sr.left() + thumbR, trackR = sr.right() - thumbR;
            float tx = trackL + (trackR - trackL) * t;
            SkPaint tp;
            tp.setAntiAlias(true);
            // Unfilled track, then the accent-filled part.
            tp.setColor(SkColorSetRGB(0xef, 0xef, 0xef));
            SkRect track = SkRect::MakeLTRB(sr.left() + 1, sr.centerY() - 2.5f, sr.right() - 1, sr.centerY() + 2.5f);
            c->drawRRect(SkRRect::MakeRectXY(track, 2.5f, 2.5f), tp);
            SkPaint tb;
            tb.setAntiAlias(true);
            tb.setStyle(SkPaint::kStroke_Style);
            tb.setColor(SkColorSetRGB(0xb2, 0xb2, 0xb2));
            c->drawRRect(SkRRect::MakeRectXY(track, 2.5f, 2.5f), tb);
            tp.setColor(SK_ColorWHITE);
            c->drawRRect(SkRRect::MakeRectXY(SkRect::MakeLTRB(track.left(), track.top(), tx, track.bottom()), 2.5f, 2.5f), tp);
            SkPaint th;
            th.setAntiAlias(true);
            th.setColor(SK_ColorWHITE);
            c->drawCircle(tx, sr.centerY(), thumbR, th);
            SkPaint tbo;
            tbo.setAntiAlias(true);
            tbo.setStyle(SkPaint::kStroke_Style);
            tbo.setColor(SkColorSetARGB(90, 0, 0, 0));
            c->drawCircle(tx, sr.centerY(), thumbR - 0.5f, tbo);
            if (ring) {
                SkPaint fr;
                fr.setAntiAlias(true);
                fr.setStyle(SkPaint::kStroke_Style);
                fr.setStrokeWidth(2);
                fr.setColor(SkColorSetRGB(0x10, 0x10, 0x10));
                c->drawCircle(tx, sr.centerY(), thumbR + 2, fr);
            }
            std::string vs = std::to_string(v) + "%";
            float w = text::width(Face::Bold, LABEL_SIZE, vs);
            drawText(c, Face::Bold, LABEL_SIZE, vs, valueX + valueW - w,
                     baselineIn(Face::Bold, LABEL_SIZE, sr.centerY() - labelH / 2, labelH), SK_ColorWHITE);
        });
    }
    checkbox(Comma, "Comma = New Line", "A word ending in a comma ends the line; what follows plays as its own line");
    select(Theme, "Animation Style:", "");
    divider();
    checkbox(Uptempo, "Uptempo Mode", "Audio visualizer under the lyrics; background, lyrics and bars bounce on kicks and snares");
    if (app_.uptempo) {
        select(AudioSource, "Audio Source:",
               "System Audio works on Windows, macOS 14.2+ and Linux (PulseAudio or PipeWire). Otherwise route audio "
               "through a loopback device like BlackHole, or use the mic.",
               150 - 16 - 2);
    }
    if (!app_.uptempoStatus.empty()) status(app_.uptempoStatus, SkColorSetRGB(0xff, 0xb3, 0x6b));
    divider();
    fileButton(Background, "Custom Background", "");
    divider();
    if (app_.renderSettingsShown) {
        checkbox(Gpu, "GPU Acceleration",
                 "Render the background, lyrics and visualizer on the graphics card. Turn off if you see glitches or a "
                 "black window. Needs a restart.");
        checkbox(Vsync, "VSync",
                 "Sync frames to the display's refresh rate so animations never tear. Off uncaps the frame rate. Needs "
                 "a restart.");
        status(app_.gpuStatusLine(), SkColorSetRGB(0x8a, 0x8a, 0x8a));
    }
    divider();
    checkbox(Debug, "Show Debug Info", "", false);
    if (app_.debug) {
        // #debug-terminal
        float titleSize = 0.7f * 16, jsonSize = 0.68f * 16;
        float titleLH = normalLineHeight(Face::Mono, titleSize);
        float jsonLH = normalLineHeight(Face::Courier, jsonSize);
        auto lines = text::wrap(Face::Courier, jsonSize, app_.debugText, cw - 22, 0, true);
        float contentH = jsonLH * static_cast<float>(lines.size());
        float preH = std::min(160.f, contentH);
        debugMaxScroll_ = std::max(0.f, contentH - preH);
        debugScroll_ = std::min(debugScroll_, debugMaxScroll_);
        float boxH = 1 + 10 + titleLH + 6 + preH + 10 + 1;
        float t = advance(boxH, 5);
        SkRect box = SkRect::MakeXYWH(x0, t, cw, boxH);
        SkRect pre = SkRect::MakeXYWH(x0 + 11, t + 11 + titleLH + 6, cw - 22, preH);
        items.push_back({DebugPre, Kind::Pre, box, None, ""});
        float scroll = debugScroll_;
        float maxScroll = debugMaxScroll_;
        drawOps.push_back([=] {
            SkRRect rr = SkRRect::MakeRectXY(box, 8, 8);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(SkColorSetARGB(217, 0, 0, 0));
            c->drawRRect(rr, bg);
            SkPaint b;
            b.setAntiAlias(true);
            b.setStyle(SkPaint::kStroke_Style);
            b.setColor(SkColorSetARGB(64, 255, 85, 85));
            c->drawRRect(rr, b);
            drawText(c, Face::Mono, titleSize, "Raw JSON Payload Console:", x0 + 11,
                     baselineIn(Face::Mono, titleSize, t + 11, titleLH), SkColorSetRGB(0xff, 0x55, 0x55));
            c->save();
            c->clipRect(pre);
            float yy = pre.top() - scroll;
            for (auto& l : lines) {
                if (yy + jsonLH >= pre.top() && yy <= pre.bottom())
                    drawText(c, Face::Courier, jsonSize, l, pre.left(), baselineIn(Face::Courier, jsonSize, yy, jsonLH),
                             SkColorSetRGB(0x55, 0xff, 0x55));
                yy += jsonLH;
            }
            c->restore();
            if (maxScroll > 0) {
                // Overlay scrollbar.
                float th = pre.height() * pre.height() / (pre.height() + maxScroll);
                float ty = pre.top() + (pre.height() - th) * (scroll / maxScroll);
                SkPaint sp;
                sp.setAntiAlias(true);
                sp.setColor(SkColorSetARGB(110, 255, 255, 255));
                c->drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(pre.right() + 3, ty, 4, th), 2, 2), sp);
            }
        });
    }

    float bottom = y + PAD + 1;
    panelRect_ = SkRect::MakeLTRB(left, top, left + panelOuterW, bottom);
    items.insert(items.begin(), Item{PanelBg, Kind::Background, panelRect_, None, ""});

    // ---- panel chrome: shadow, backdrop blur, glass, border
    SkRRect prr = SkRRect::MakeRectXY(panelRect_, 14, 14);
    {
        // box-shadow 0 16px 40px rgba(0,0,0,.6), outside the box only.
        SkPaint sh;
        sh.setAntiAlias(true);
        sh.setColor(SkColorSetARGB(153, 0, 0, 0));
        sh.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 20));
        c->save();
        c->clipRRect(prr, SkClipOp::kDifference, true);
        c->drawRRect(prr.makeOffset(0, 16), sh);
        c->restore();
    }
    {
        c->save();
        c->clipRRect(prr, true);
        auto backdrop = SkImageFilters::Blur(25, 25, SkTileMode::kClamp, nullptr);
        SkCanvas::SaveLayerRec rec(&panelRect_, nullptr, backdrop.get(), 0);
        c->saveLayer(rec);
        SkPaint glass;
        glass.setColor(SkColorSetARGB(179, 10, 10, 15));
        c->drawPaint(glass);
        c->restore();
        c->restore();
        SkPaint border;
        border.setAntiAlias(true);
        border.setStyle(SkPaint::kStroke_Style);
        border.setColor(GLASS_BORDER);
        c->drawRRect(prr.makeOffset(0, 0), border);
    }
    for (auto& op : drawOps) op();

    // ---- open select menu
    popupRows_.clear();
    popupRect_ = SkRect::MakeEmpty();
    if (openSelect_ != None) {
        SkRect anchor = SkRect::MakeEmpty();
        for (auto& it : items) if (it.id == openSelect_ && it.kind == Kind::Select) anchor = it.rect;
        if (anchor.isEmpty()) {
            openSelect_ = None;
        } else {
            SelectDef def = selectDef(openSelect_);
            float rowH = 22;
            float widest = anchor.width();
            for (auto& o : def.options) widest = std::max(widest, text::width(Face::Regular, 13, o.second) + 44);
            float h = rowH * static_cast<float>(def.options.size()) + 10;
            float py = anchor.bottom() + 4;
            popupRect_ = SkRect::MakeXYWH(anchor.left(), py, widest, h);
            SkRRect rr = SkRRect::MakeRectXY(popupRect_, 8, 8);
            SkPaint sh;
            sh.setAntiAlias(true);
            sh.setColor(SkColorSetARGB(120, 0, 0, 0));
            sh.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 8));
            c->drawRRect(rr.makeOffset(0, 4), sh);
            c->save();
            c->clipRRect(rr, true);
            auto backdrop = SkImageFilters::Blur(20, 20, SkTileMode::kClamp, nullptr);
            SkCanvas::SaveLayerRec rec(&popupRect_, nullptr, backdrop.get(), 0);
            c->saveLayer(rec);
            SkPaint bg;
            bg.setColor(SkColorSetARGB(235, 40, 40, 46));
            c->drawPaint(bg);
            c->restore();
            c->restore();
            SkPaint b;
            b.setAntiAlias(true);
            b.setStyle(SkPaint::kStroke_Style);
            b.setColor(SkColorSetARGB(40, 255, 255, 255));
            c->drawRRect(rr, b);
            for (size_t i = 0; i < def.options.size(); i++) {
                SkRect row = SkRect::MakeXYWH(popupRect_.left() + 5, py + 5 + rowH * static_cast<float>(i),
                                              popupRect_.width() - 10, rowH);
                popupRows_.push_back(row);
                bool hov = popupHover_ == static_cast<int>(i);
                if (hov) {
                    SkPaint hp;
                    hp.setAntiAlias(true);
                    hp.setColor(SkColorSetRGB(0x0a, 0x64, 0xd8));
                    c->drawRRect(SkRRect::MakeRectXY(row, 4, 4), hp);
                }
                if (def.options[i].first == def.value) drawText(c, Face::Bold, 12, "✓", row.left() + 7,
                                                                 baselineIn(Face::Bold, 12, row.top(), rowH), SK_ColorWHITE);
                drawText(c, Face::Regular, 13, def.options[i].second, row.left() + 24,
                         baselineIn(Face::Regular, 13, row.top(), rowH), SK_ColorWHITE);
            }
        }
    }

    // ---- tooltip (title attribute), after the pointer rests ~0.8s
    const Item* hov = nullptr;
    for (auto it = items.rbegin(); it != items.rend(); ++it)
        if (it->rect.contains(mx_, my_)) {
            hov = &*it;
            break;
        }
    if (hov && !hov->tooltip.empty() && openSelect_ == None && now - hoverSince_ > 800 && !draggingSlider_) {
        float size = 11;
        auto lines = text::wrap(Face::Regular, size, hov->tooltip, 300);
        float lh = normalLineHeight(Face::Regular, size);
        float tw = 0;
        for (auto& l : lines) tw = std::max(tw, text::width(Face::Regular, size, l));
        float bw = tw + 12, bh = lh * static_cast<float>(lines.size()) + 6;
        float bx = std::min(tipX_ + 6, W - bw - 4);
        float by = tipY_ + 20;
        SkRect br = SkRect::MakeXYWH(bx, by, bw, bh);
        SkPaint sh;
        sh.setAntiAlias(true);
        sh.setColor(SkColorSetARGB(80, 0, 0, 0));
        sh.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 3));
        c->drawRRect(SkRRect::MakeRectXY(br.makeOffset(0, 1), 4, 4), sh);
        SkPaint bg;
        bg.setAntiAlias(true);
        bg.setColor(SkColorSetRGB(0xf2, 0xf2, 0xf2));
        c->drawRRect(SkRRect::MakeRectXY(br, 4, 4), bg);
        float yy = by + 3;
        for (auto& l : lines) {
            drawText(c, Face::Regular, size, l, bx + 6, baselineIn(Face::Regular, size, yy, lh), SkColorSetRGB(0x1d, 0x1d, 0x1f));
            yy += lh;
        }
    }

    // Labels' rects are hit by id: give label items their target id.
    for (auto& it : items) if (it.kind == Kind::Label) it.id = it.target == None ? PanelBg : it.target;
    items_ = std::move(items);
    (void)winH;
}
