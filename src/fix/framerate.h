#pragma once
#include <cstdint>
#include <optional>

#include "config.h"
#include "hudstate.h"
#include "pe_image.h"
#include "timing.h"

namespace opwsfix {

// Frame cap above 60 FPS.
//  * The engine reads its target fps once, at startup, from the EngineScheme getter (60.0f when the
//    in-game option is "60", 30.0f otherwise) and derives the limiter target and the FIXED update step
//    (dt = 1/fps) from it. The settings apply also passes it to the dynamic-resolution controller as its
//    target. The "60" branch of the getter is rewritten to return the configured cap.
//  * Optionally the limiter (Sleep(1) loop, ~1 ms jitter) is replaced in every .rdata vtable slot that
//    points to it (app::Engine and vw::EngineProxy; 2 in build 4402468) by a high-resolution waitable
//    timer + short spin with the same pacing semantics. The original limiter was the game's only caller of
//    timeBeginPeriod(1), which the CRI audio thread's Sleep() relies on: the replacement requests it once.
//  * The CRI ADX2 audio server frequency is set at boot to fps*2; it is pinned to the original 120 Hz
//    (330 Hz at 165 FPS shrank the WASAPI buffer to ~12 ms and starved the output: crackling audio).
//  * Variable step (needs the replacement limiter): the engine reads its step from Engine+0x28 only in the frame
//    step (3 reads, before the limiter). The limiter writes the measured period of the frame that just ended there,
//    so frames below the cap advance the game by their real duration (timing.h: VariableDt). It is available
//    whenever VariableTimestep=1 or a ToggleKey is bound; VariableTimestep picks the start state and the key
//    switches it in game.
//  * The limiter also polls the hotkeys every frame (SpinToggleKey, ToggleKey and the [Mouse] ToggleKey).
// Init must run before the game's main loop starts (DllMain of an early-loaded plugin).
class Framerate {
public:
    void Init(const opws::ImageInfo& img, const Config& cfg);

    float cap() const { return cap_; }
    unsigned refreshHz() const { return refreshHz_; }
    bool limiterActive() const { return limiterActive_; }

    // Diagnostics (worker thread): waits for the engine and returns the fps it adopted (nullopt on timeout).
    std::optional<float> WaitEngineFps(const opws::ImageInfo& img) const;

    // Frames paced by the replacement limiter so far, and the clock it uses (us).
    static uint64_t FrameCount();
    static int64_t NowUs();
    // Longest frame (limiter-to-limiter, us) since the previous call, and frames that took longer than 1.25x the
    // target so far (both from the replacement limiter).
    static int64_t TakeWorstFrameUs();
    static uint64_t SlowFrameCount();
    // Limiter spin since the previous call: average spin budget and real spin per frame that waited, the adaptive
    // estimate now (also computed in fixed mode, for comparison), timer wakes that came after the frame's deadline,
    // frames that ended more than snapUs late (the only ones the variable step does not snap), sleeps ignored as
    // stalls, timer failures, panic holds started, and the timer lateness histogram of every recorded sleep.
    struct SpinStats {
        bool adaptive = false;
        bool mixed = false;  // the spin toggle key was pressed during the period
        int permille = kDefaultSpinPermille;
        double avgSpinUs = 0, avgSpunUs = 0;
        int64_t estimateUs = 0;
        uint64_t pacedFrames = 0, lateWakes = 0, overSnap = 0, stalls = 0, timerFailures = 0;
        int64_t snapUs = 0, worstOverUs = 0;
        uint32_t panics = 0;
        LatenessHistogram lateness;
    };
    static SpinStats TakeSpinStats();
    // Variable update step (VariableTimestep): whether it is on now, and the steps the game advanced by since the
    // previous call (recorded in both modes, so game speed = sum of steps / real time).
    static bool VariableStepOn();
    // For the HUD (hudexport.cpp): the variable step and the adaptive spin (on = adaptive), with their change counts.
    static ToggleState::Snapshot VariableStepState();
    static ToggleState::Snapshot AdaptiveSpinState();
    static DtWindow TakeDtWindow();
    // The ToggleKey works (the step is available; false after a failed check of the engine's step).
    static bool VariableStepArmed();
    // The variable step was switched since the previous call.
    static bool TakeVariableStepToggled();

private:
    bool PatchGetter(const opws::ImageInfo& img);
    bool InstallLimiter(const opws::ImageInfo& img, const Config& cfg);
    bool PinAudioServerFrequency(const opws::ImageInfo& img);
    void RaiseTimerResolution(const opws::ImageInfo& img);
    void ConfigureVariableStep(const opws::ImageInfo& img, const Config& cfg);

    float cap_ = 60.f;
    unsigned refreshHz_ = 0;
    bool limiterActive_ = false;
};

}  // namespace opwsfix
