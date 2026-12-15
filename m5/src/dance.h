// Dancing to the music the microphone hears (web/server/docs/m5-firmware.md, "踊る").
//
// While dancing, the microphone feeds the beat tracker instead of the app; on each beat the head
// moves, the LEDs flash and the mouth opens. main.cpp owns the microphone: it starts it, passes
// the frames here, and stops it when something else needs it.
#pragma once

#include <Arduino.h>

namespace dance {

/// Why a dance ended, as sent in `dance.end`.
enum class End { Stopped, Quiet, Interrupted };

/// Starts dancing: the face and balloon say it is listening for music.
void start();
/// Stops dancing and puts the head, LEDs and face back. Sends nothing.
void stop();
bool active();

/// The microphone (re)started for the dance: the beat tracker starts over.
void micStarted();
/// Recorded samples, 16 kHz mono.
void push(const int16_t* samples, size_t count);

/// Runs the moves, lights and mouth that are due. Call from loop().
void update();

/// The dance ended by itself (no beat for config::kDanceQuietStopMs): sets `why` and returns true
/// once. The caller stops the microphone, calls stop() and tells the app.
bool takeEnded(End& why);

/// "stopped", "quiet" or "interrupted".
const char* endName(End why);

}  // namespace dance
