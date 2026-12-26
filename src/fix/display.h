#pragma once
#include <optional>

#include "advice.h"
#include "config.h"
#include "pe_image.h"

namespace opwsfix {

// Resolutions above 1080p and 21:9.
//  * DPI: OPWS.exe has no DPI-awareness manifest, so with Windows scaling (e.g. 125%) the game sees a
//    virtualized desktop (3440x1440 -> 2752x1152) and its resolution list tops out around 1080p. The
//    process is declared per-monitor DPI aware before the game creates its window.
//  * Aspect: in borderless/exclusive mode the game lists only resolutions of ONE aspect - the table entry
//    (16:9, 16:10 or 4:3; h/w doubles plus an integer copy) that matches the monitor, else 16:9. The 4:3
//    slot is replaced by the monitor's aspect (e.g. 43:18 for 3440x1440): the monitor is then detected as
//    supported and its native resolution is listed (16:9 sizes are no longer offered in those modes).
//  * Movie fill (optional): story/title movies fill the width of a wide screen (cropping top and bottom) instead of
//    being pillarboxed.
// ApplyDpiAwareness/PatchAspect/PatchMovieFill must run before the game's main loop starts (DllMain).
class Display {
public:
    void ApplyDpiAwareness();
    bool PatchAspect(const opws::ImageInfo& img, const Config& cfg);
    bool PatchMovieFill(const opws::ImageInfo& img);

    bool aspectPatched() const { return patched_; }
    uint32_t aspectW() const { return aspectW_; }
    uint32_t aspectH() const { return aspectH_; }

    // Diagnostics (worker thread): waits until the game applied its settings and returns them.
    std::optional<GameSettings> WaitSettings(const opws::ImageInfo& img) const;

private:
    bool patched_ = false;
    uint32_t aspectW_ = 0, aspectH_ = 0;
};

}  // namespace opwsfix
