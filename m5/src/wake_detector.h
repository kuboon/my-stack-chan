// Finds the call 「スタックちゃん」 in what the microphone hears, with Koyori-CMD (lib/koyori-cmd).
// Plain C++: the host test runs the same code (test/host/test_wake.cpp). wake.* runs it in a task.
//
// Koyori-CMD follows the average of the sound it is given, and hears a call worse after a long
// stretch of room noise than from a fresh start. So it is only given sound that stands out from
// the room, from a little before it began, and starts afresh each time. A quiet room then costs
// nothing but the loudness of each frame.
#pragma once

#include <KoyoriCMD.h>

#include <cstddef>
#include <cstdint>

class WakeDetector {
public:
    /// What was heard, when it was at least a little like the call.
    struct Heard {
        bool woke;    // like enough: this is the call
        float score;  // 0 to 1
        char kana[64];
    };

    /// Samples each push() takes: 50 ms, a microphone frame (config::kMicFrameSamples).
    static constexpr size_t kFrame = 800;
    /// From this score on it is the call. Lower it if calls are missed, raise it if other words
    /// wake it.
    static constexpr float kThreshold = 0.60f;
    /// Below the threshold, sounds from this score on are still reported, to tune it.
    static constexpr float kNearMiss = 0.45f;

    WakeDetector();

    /// Forgets the sound so far (the microphone was off).
    void reset();
    /// The next kFrame samples, 16 kHz. Returns true when `out` was filled.
    bool push(const int16_t* samples, Heard& out);
    /// Whether the last frame was given to the recognizer.
    bool awake() const { return open_; }

private:
    static constexpr int kLeadFrames = 6;    // given along from before the sound began
    static constexpr int kCloseFrames = 13;  // of quiet; Koyori-CMD decides after about 0.5 s
    static constexpr float kRatio = 1.6f;    // over the room's level (RMS) is a sound
    static constexpr float kMinLevel = 60;   // never a sound below this RMS

    static void onResult(const koyoricmd::Result& r, void* self);

    KoyoriCMD<4> engine_;
    int16_t lead_[kLeadFrames][kFrame];
    int leadNext_ = 0;
    int leadCount_ = 0;
    float room_ = -1;  // the room's level; negative: not known yet
    bool open_ = false;
    int quiet_ = 0;
    Heard* out_ = nullptr;
    bool got_ = false;
};
