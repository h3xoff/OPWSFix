#pragma once
// Wide UI: the game's 2D UI on screens wider than 16:9.
//  * Canvas: each UI layer's root node is a virtual canvas of 1920x1080 units at 16:9 and wider (centred, scaled by
//    H/1080), so on 21:9 the whole UI is a centred 16:9 block. After the game's canvas setup the root is widened to
//    W*1080/H units (aspect.h, WideCanvasWidth); nodes the layouts anchor to the canvas edges then sit at the real
//    screen edges, centred ones stay centred, and mouse hit tests, 3D markers and effects follow on their own.
//  * Backgrounds: full-screen menu pictures take their size from their texture (1920 units wide, 4:3 or 16:9 art)
//    and stay centred. Before each node's update, a horizontally centred 1920-wide picture (or panel) under a widened
//    root is resized to the canvas width (Config::bgFill: stretch, slice, cover; off keeps it).
//  * Diagnostics: a key writes every visible layer and node to the log.
// Install from DllMain (before the game builds any UI). The hooks run on the game's UI update thread.
#include "config.h"
#include "pe_image.h"

namespace opwsfix {

bool InstallWideUi(const opws::ImageInfo& img, const Config& cfg);

}  // namespace opwsfix
