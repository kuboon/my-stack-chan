// Being called: 「スタックちゃん」 makes it listen, with no touch (web/server/docs/m5-firmware.md,
// "呼びかけ"). The detector (wake_detector.*) runs in its own task; what the microphone hears for it
// stays in the StackChan. main.cpp owns the microphone: it is on for this only while nothing else
// needs it, and off while the StackChan speaks.
#pragma once

#include <Arduino.h>

namespace wake {

/// Something like the call was heard.
struct Event {
    bool woke;       // it was the call; otherwise only near it, reported to tune the threshold
    float score;     // 0 to 1; WakeDetector::kThreshold and up wakes
    char kana[64];   // what the detector heard
    int load;        // of one CPU core while the detector works on a sound, in percent
};

/// Makes the detector and its task. False (and no waking) when there is no memory for them.
bool begin();
bool ready();

/// Whether being called is on, as the user set it. Kept across restarts.
bool enabled();
void setEnabled(bool on);

/// The microphone came on for this, or went away.
void micStarted();
void micStopped();
/// Recorded samples, 16 kHz, a microphone frame at a time.
void push(const int16_t* samples, size_t count);

/// What was heard since micStarted(), once each.
bool poll(Event& out);

}  // namespace wake
