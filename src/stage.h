// Draws one frame of everything under the control panel: the blurred,
// drifting cover, the vignette, the Uptempo bars and the lyric scene, with
// every style.css animation computed from the clock.
#pragma once

#include "include/core/SkCanvas.h"

class App;

void drawStage(SkCanvas* canvas, App& app, double now, float width, float height);

// Drops the images cached for drawing (they live on the GPU): call before
// the GPU context goes away.
void releaseStageCaches();
