// The control panel (index.html's .controls-panel), drawn with Skia:
// text and number fields, checkboxes, selects, the Sideways slider, file
// buttons, status lines and the debug console, with Chrome's behaviour for
// focus, stepping, tooltips and the Space shortcut.
#pragma once

#include "include/core/SkCanvas.h"
#include "text.h"

#include <SDL3/SDL.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

class App;

class Panel {
public:
    explicit Panel(App& app, SDL_Window* window);

    void draw(SkCanvas* canvas, double now, float width, float height);

    // Input, in CSS px. Return true when the panel used the event.
    void mouseMove(float x, float y);
    bool mouseDown(float x, float y, int clicks);
    void mouseUp(float x, float y);
    bool wheel(float x, float y, float dy);
    void keyDown(SDL_Keycode key, SDL_Keymod mod);
    void textInput(const char* utf8);

    SDL_SystemCursor cursor() const;
    bool editingText() const;

private:
    enum Id {
        None, Host, Port, Lead, MaxLine, NoteDelay, EndEarly, NoLyricsNote, ManualLrc, HoldLine, Mode, Sideways,
        Comma, Theme, Uptempo, AudioSource, Background, Gpu, Vsync, Debug, DebugPre, PanelBg,
    };
    enum class Kind { Label, Text, Number, Check, Select, Range, File, Pre, Background };

    struct Item {
        Id id;
        Kind kind;
        SkRect rect;
        Id target = None;      // labels: the control they're for
        std::string tooltip;
        bool disabled = false;
    };

    struct Field {
        std::string text;
        size_t caret = 0, anchor = 0;
        float scroll = 0;
        bool number = false;
        double step = 1, min = -1e300, max = 1e300;
        Face face;
        float fontSize;
        bool center = false;
    };

    struct SelectDef {
        std::vector<std::pair<std::string, std::string>> options; // value, label
        std::string value;
    };

    void layoutAndDraw(SkCanvas* c, double now, bool draw);
    void focus(Id id, bool keyboard);
    void activate(Id id);                 // click / Space on a control
    void fieldChanged(Id id);
    void setCheck(Id id, bool on);
    bool checkValue(Id id) const;
    SelectDef selectDef(Id id) const;
    void chooseOption(Id id, const std::string& value);
    void stepNumber(Id id, int dir);
    void openFile(Id id);
    const Item* hit(float x, float y) const;
    bool focusable(Id id) const;
    std::vector<Id> tabOrder() const;
    size_t caretFromX(Id id, float x) const;
    float sliderValueFromX(float x) const;
    void setSlider(int value, bool commit);

    App& app_;
    SDL_Window* window_;
    std::map<Id, Field> fields_;
    std::vector<Item> items_;
    bool hidden_ = false;
    double toggledAt = -1e9;
    float mx_ = -1, my_ = -1;
    Id hover_ = None;
    Id focus_ = None;
    bool keyboardFocus_ = false;
    Id pressed_ = None;
    bool draggingText_ = false;
    bool draggingSlider_ = false;
    Id openSelect_ = None;
    int popupHover_ = -1;
    SkRect popupRect_;
    std::vector<SkRect> popupRows_;
    float debugScroll_ = 0, debugMaxScroll_ = 0;
    double hoverSince_ = 0;
    float tipX_ = 0, tipY_ = 0;
    double caretBlinkStart_ = 0;
    SkRect panelRect_;
};
