// The StackChan's own voice: Japanese text to speech on the device with mame-tts-esp32
// (lib/mame-tts-esp32; web/server/docs/m5-firmware.md, "自分の声"). No iPad and no network.
//
// Sentences come in with say() and are made one after the other in a task of their own, which
// puts the sound into audio::'s playback buffer. The engine exists only while a speech is being
// made: it takes about 260 KB, most of it in PSRAM, which the camera needs at other times.
#pragma once

#include <Arduino.h>

namespace tts {

/// How a speech went, for the log and the app.
struct Report {
    /// Empty, or why a sentence could not be spoken (mame-tts' error name).
    const char* error = "";
    uint32_t firstMs = 0;   // from the first say() to the first sample
    uint32_t audioMs = 0;   // length of the speech
    uint32_t synthMs = 0;   // time spent making it (without waiting for room in the buffer)
    uint32_t internalMin = 0;  // the least internal RAM that was free meanwhile, in bytes
    bool modelsInPsram = false;
};

/// Starts the task, which makes and drops an engine once to see that it fits. Call last in setup().
void begin();
/// Whether the voice can be used.
bool ready();

/// Starts a speech in this voice (audio::beginSpeech() included). Drops an earlier one.
void startSpeech();
/// Adds a sentence (UTF-8) to the speech.
void say(const char* text);
/// No more sentences: the speech ends when the last one has been made and played.
void finishSpeech();
/// Drops what is being made. Call before a speech that comes from elsewhere starts.
void cancel();

/// The report of the last finished speech, once.
bool takeReport(Report& out);

}  // namespace tts
