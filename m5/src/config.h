#pragma once

#include <cstddef>
#include <cstdint>

#define STACKCHAN_FIRMWARE_VERSION "0.2.0"
#define STACKCHAN_MODEL "K151"

namespace config {

/// Audio on the wire and on the device: 16 kHz, 16-bit, mono (web/server/docs/protocol.md).
constexpr uint32_t kSampleRate = 16000;
/// Samples per microphone frame sent to the app: 50 ms.
constexpr size_t kMicFrameSamples = 800;
/// A hand that stays on the head this long is listened to, until the hand goes (not a tap).
constexpr uint32_t kHeadHoldMs = 400;
/// The LEDs while it listens because it was called (「スタックちゃん」).
constexpr uint8_t kWokenLed[3] = {0, 90, 120};
/// How long a notice such as "よびかけ: オン" stays in the balloon.
constexpr uint32_t kNoticeMs = 3000;
/// Longest a recording runs before it stops by itself.
constexpr uint32_t kMaxListenMs = 15000;
/// While dancing: how far ahead of a beat the beat tracker announces it, so that the head can
/// start moving in time (a move is sent up to about 240 ms before its beat).
constexpr uint32_t kDanceLookaheadMs = 450;
/// While dancing: how long sound takes from the microphone to dance::push(). Raise it if the head
/// moves after the beat, lower it if before.
constexpr uint32_t kDanceMicLatencyMs = 80;
/// While dancing: how long a beat's LED flash takes to fade.
constexpr uint32_t kDanceFlashMs = 250;
/// While dancing: the LEDs and mouth are redrawn at most this often.
constexpr uint32_t kDanceDrawMs = 33;
/// A dance stops by itself after this long without a beat.
constexpr uint32_t kDanceQuietStopMs = 15000;
/// The balloon while the dance listens for a beat.
constexpr const char* kDanceListeningText = "♪ きいてるよ";
/// Seconds of speech the playback buffer holds (PSRAM).
constexpr size_t kPlaybackSeconds = 60;
/// After speak.end: a speech whose playback has not moved for this long is given up, so that
/// speak.done still goes out (and a dance gets its microphone back).
constexpr uint32_t kSpeechStallMs = 3000;
/// Before speak.end: how long a speech waits for more PCM from the app before it is given up.
constexpr uint32_t kSpeechWaitMs = 30000;
/// The StackChan's own voice (tts.*): a mame_tts_voice_t (the model in the firmware, kome-tts's, has
/// learned only 1, mio), its pitch in semitones and its speed.
constexpr int kTtsVoice = 1;
constexpr float kTtsPitch = 3.0f;
constexpr float kTtsSpeed = 1.0f;
/// The voice's models (405 KB) are copied to PSRAM while it speaks if this much is free there: the
/// copy, the engine's buffers (about 220 KB), and some for the others.
constexpr size_t kTtsModelCopyMinFree = 1000 * 1024;
/// How long the voice's engine stays when the end of its speech does not come.
constexpr uint32_t kTtsKeepMs = 10000;
/// How long playback keeps trying when the speaker refuses a chunk.
constexpr uint32_t kSpeakerRetryMs = 1000;
/// How long the screen must be held to forget the pairing.
constexpr uint32_t kUnpairHoldMs = 10000;
/// How long a pairing waits for the touch that approves it.
constexpr uint32_t kPairingTimeoutMs = 60000;
/// How long a new WebSocket has to authenticate.
constexpr uint32_t kAuthTimeoutMs = 5000;
/// How long boot waits for the saved home Wi-Fi before it starts the AP instead.
constexpr uint32_t kHomeJoinTimeoutMs = 20000;
/// How long the app's `wifi.connect` may try.
constexpr uint32_t kWifiTryTimeoutMs = 15000;
/// How long after `wifi.result` (ok) or `wifi.forget` the StackChan restarts.
constexpr uint32_t kWifiRestartDelayMs = 3000;
/// How long the head stays where `look` put it before the idle motion moves it again.
constexpr uint32_t kLookHoldMs = 30000;
/// The longest the end of a recording waits for the spoken-command result (normally ~0.5 s).
constexpr uint32_t kCommandWaitMs = 3000;
/// How long an ota.begin token can wait for its upload.
constexpr uint32_t kOtaTokenTtlMs = 120000;
/// A newly updated firmware is kept once it has run this long; a reset before boots the old one.
constexpr uint32_t kOtaProbationMs = 30000;
/// After a successful update, how long until the restart (so ota.result reaches the app).
constexpr uint32_t kOtaRestartDelayMs = 1500;
/// Without an app, how long the face stays up after a spoken command.
constexpr uint32_t kCommandSessionMs = 10000;
/// Frames the camera drops while its exposure settles, before the one it keeps.
constexpr int kCameraWarmupFrames = 6;
/// frame2jpg()'s quality, 1 to 100.
constexpr uint8_t kCameraJpegQuality = 80;

}  // namespace config
