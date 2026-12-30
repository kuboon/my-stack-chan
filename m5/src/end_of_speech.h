// Finds where the speaker stopped, from the loudness of the recording: speech, then enough quiet.
// The same rules as the app's (ios/StackChanKit, EndOfSpeech.swift), for a recording that nobody
// else ends: the StackChan was called, and no app is connected. Plain C++ (host test: test_wake).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

class EndOfSpeech {
public:
    /// Quiet after speech that ends it, speech needed before that (a click is not speech), and how
    /// long to wait for any speech at all.
    static constexpr int kQuietMs = 800;
    static constexpr int kSpeechMs = 250;
    static constexpr int kNothingMs = 6000;

    void reset() { *this = EndOfSpeech(); }

    /// The next samples, 16 kHz. Returns true once, when the recording should stop.
    bool push(const int16_t* samples, size_t count) {
        bool ended = false;
        for (size_t i = 0; i < count; i++) {
            sum_ += float(samples[i]) * samples[i];
            if (++filled_ < kFrame) continue;
            ended |= step(std::sqrt(sum_ / kFrame));
            sum_ = 0;
            filled_ = 0;
        }
        return ended;
    }

private:
    static constexpr int kFrameMs = 20;
    static constexpr int kFrame = 16 * kFrameMs;

    bool step(float level) {
        if (done_) return false;
        frames_++;
        if (room_ < 0) room_ = level;
        if (level > std::max(room_ * 3.2f, 300.0f)) {
            speech_++;
            quiet_ = 0;
        } else {
            quiet_++;
            room_ = room_ * 0.95f + level * 0.05f;
        }
        done_ = speech_ * kFrameMs >= kSpeechMs ? quiet_ * kFrameMs >= kQuietMs : frames_ * kFrameMs >= kNothingMs;
        return done_;
    }

    float sum_ = 0;
    int filled_ = 0;
    float room_ = -1;
    int frames_ = 0, speech_ = 0, quiet_ = 0;
    bool done_ = false;
};
