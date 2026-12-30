#include "audio.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <cmath>

#include "config.h"

namespace audio {
namespace {

// Playback: a ring buffer in PSRAM, fed from the network task and drained here.
uint8_t* ring = nullptr;
size_t ringSize = 0;
size_t ringHead = 0;  // write position
size_t ringTail = 0;  // read position
portMUX_TYPE ringLock = portMUX_INITIALIZER_UNLOCKED;

constexpr size_t kPlayChunk = 1600;  // samples, 100 ms at 16 kHz
constexpr int kPlayBuffers = 3;
int16_t playBuf[kPlayBuffers][kPlayChunk];
int playIndex = 0;
float level = 0;

volatile bool speaking = false;
volatile bool speechEnded = false;
volatile bool held = false;
volatile uint32_t speechRate = config::kSampleRate;
// When the speech last moved: PCM came in, or a chunk went to the speaker.
volatile uint32_t lastProgress = 0;
uint32_t speakerRefusedSince = 0;  // 0: the last chunk was taken

// Recording: three rotating buffers, as M5Unified's microphone queues two at a time.
constexpr int kRecBuffers = 3;
int16_t recBuf[kRecBuffers][config::kMicFrameSamples];
int recIndex = 0;
int recQueued = 0;
bool listening = false;
uint32_t listenStarted = 0;
uint32_t listenMax = 0;  // 0: no limit

size_t ringAvailable() { return (ringHead + ringSize - ringTail) % ringSize; }

size_t ringRead(uint8_t* out, size_t len) {
    portENTER_CRITICAL(&ringLock);
    size_t n = std::min(len, ringAvailable());
    for (size_t i = 0; i < n; i++) {
        out[i] = ring[ringTail];
        ringTail = (ringTail + 1) % ringSize;
    }
    portEXIT_CRITICAL(&ringLock);
    return n;
}

// isEnabled() only says that the pins are configured. The speaker starts itself on the first
// playRaw() and the microphone on the first record(); these stop the other one first.
void useSpeaker() {
    if (M5.Mic.isRunning()) M5.Mic.end();
}

void useMic() {
    if (M5.Speaker.isRunning()) {
        M5.Speaker.stop();
        M5.Speaker.end();
    }
}

void logMemory(const char* what) {
    log_w("audio: %s (internal free %u, largest %u)", what, unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

/// Ends the speech now, as if it had played to the end.
void giveUpSpeech(void (*onSpeechDone)()) {
    M5.Speaker.stop();
    portENTER_CRITICAL(&ringLock);
    ringHead = ringTail = 0;
    portEXIT_CRITICAL(&ringLock);
    speaking = false;
    speechEnded = false;
    speakerRefusedSince = 0;
    level = 0;
    onSpeechDone();
}

float rms(const int16_t* s, size_t n) {
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += double(s[i]) * s[i];
    return n ? std::sqrt(sum / n) / 32768.0f : 0;
}

}  // namespace

void begin() {
    ringSize = config::kSampleRate * 2 * config::kPlaybackSeconds;
    ring = static_cast<uint8_t*>(ps_malloc(ringSize));
    if (!ring) {
        ringSize = config::kSampleRate * 2 * 4;  // no PSRAM: 4 seconds
        ring = static_cast<uint8_t*>(malloc(ringSize));
    }
    auto mic = M5.Mic.config();
    mic.sample_rate = config::kSampleRate;
    M5.Mic.config(mic);
    M5.Speaker.setVolume(200);
}

void startListening(uint32_t maxMs) {
    if (listening || speaking) return;
    useMic();
    listening = true;
    listenStarted = millis();
    listenMax = maxMs;
    recIndex = 0;
    recQueued = 0;
}

void stopListening() { listening = false; }

void limitListening(uint32_t maxMs) {
    listenStarted = millis();
    listenMax = maxMs;
}

bool isListening() { return listening || recQueued > 0; }

size_t pushSpeech(const uint8_t* data, size_t len) {
    if (!ring || !len) return 0;
    size_t taken = 0;
    portENTER_CRITICAL(&ringLock);
    for (; taken < len; taken++) {
        size_t next = (ringHead + 1) % ringSize;
        if (next == ringTail) break;  // full: drop the rest
        ring[ringHead] = data[taken];
        ringHead = next;
    }
    portEXIT_CRITICAL(&ringLock);
    lastProgress = millis();
    return taken;
}

void beginSpeech(uint32_t sampleRate) {
    listening = false;
    portENTER_CRITICAL(&ringLock);
    ringHead = ringTail = 0;
    portEXIT_CRITICAL(&ringLock);
    speechEnded = false;
    held = false;
    speechRate = sampleRate;
    speakerRefusedSince = 0;
    lastProgress = millis();
    speaking = true;
}

void holdSpeech(bool hold) { held = hold; }

void endSpeech() {
    lastProgress = millis();
    held = false;
    speechEnded = true;
}

bool isSpeaking() { return speaking; }

float speechLevel() { return level; }

void update(void (*onFrame)(const int16_t*, size_t), void (*onSpeechDone)()) {
    // Recording. record() returns once the buffer is queued; with two in flight, the one queued
    // two calls ago is complete.
    if (listening && listenMax && millis() - listenStarted > listenMax) listening = false;
    if (listening) {
        if (M5.Mic.record(recBuf[recIndex], config::kMicFrameSamples, config::kSampleRate)) {
            recQueued++;
            if (recQueued >= 3) {
                onFrame(recBuf[(recIndex + 1) % kRecBuffers], config::kMicFrameSamples);
                recQueued--;
            }
            recIndex = (recIndex + 1) % kRecBuffers;
        }
    } else if (recQueued > 0) {
        const uint32_t waitFrom = millis();
        while (M5.Mic.isRecording() && millis() - waitFrom < 500) delay(1);
        // The last `recQueued` buffers, oldest first.
        for (int k = recQueued; k > 0; k--) {
            onFrame(recBuf[(recIndex - k + kRecBuffers) % kRecBuffers], config::kMicFrameSamples);
        }
        recQueued = 0;
    }

    // Playback.
    if (!speaking) return;
    useSpeaker();
    while (M5.Speaker.isPlaying(0) < 2) {
        if (held && M5.Speaker.isPlaying(0) == 0) break;  // dry: wait for the voice to get ahead
        size_t avail = ringAvailable() & ~size_t(1);  // whole samples only
        bool last = speechEnded;
        if (avail < kPlayChunk * 2 && !last) break;  // wait for a whole chunk
        if (avail < 2) break;
        int16_t* buf = playBuf[playIndex];
        size_t got = ringRead(reinterpret_cast<uint8_t*>(buf), std::min(avail, kPlayChunk * 2)) / 2;
        if (!got) break;
        level = std::min(1.0f, rms(buf, got) * 4.0f);
        if (!M5.Speaker.playRaw(buf, got, speechRate, false, 1, 0, false)) {
            // The speaker did not start. The chunk is lost; the next one tries again.
            if (!speakerRefusedSince) {
                speakerRefusedSince = millis();
                logMemory("the speaker refused a chunk");
            }
            break;
        }
        speakerRefusedSince = 0;
        lastProgress = millis();
        playIndex = (playIndex + 1) % kPlayBuffers;
    }
    if (speechEnded && ringAvailable() < 2 && M5.Speaker.isPlaying(0) == 0) {
        speaking = false;
        speechEnded = false;
        level = 0;
        onSpeechDone();
        return;
    }
    if (M5.Speaker.isPlaying(0) == 0) level = 0;

    // Never stay "speaking": the app waits for speak.done, and a dance for its microphone.
    // lastProgress may move on in the network task meanwhile, hence the signed difference.
    const uint32_t now = millis();
    const int32_t still = int32_t(now - lastProgress);
    if (speakerRefusedSince && now - speakerRefusedSince > config::kSpeakerRetryMs) {
        logMemory("gave up a speech: the speaker does not start");
        giveUpSpeech(onSpeechDone);
    } else if (still > int32_t(speechEnded ? config::kSpeechStallMs : config::kSpeechWaitMs)) {
        logMemory(speechEnded ? "gave up a speech: playback stopped moving" : "gave up a speech: no PCM came");
        giveUpSpeech(onSpeechDone);
    }
}

}  // namespace audio
