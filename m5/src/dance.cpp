#include "dance.h"

#include <M5StackChan.h>

#include "audio.h"
#include "beat_tracker.h"
#include "config.h"
#include "dance_moves.h"
#include "screen.h"

namespace dance {
namespace {

// Made on the first dance, in PSRAM (BeatTracker::make): internal RAM has no 20 KB to spare.
BeatTracker* tracker = nullptr;

bool dancing = false;
bool ended = false;
uint32_t startedAt = 0;
uint32_t lastBeatAt = 0;  // millis() when a beat was last announced (0: none yet)
uint32_t shownBpm = 0;    // the tempo in the balloon (0: still listening)
// millis() and the tracker's clock when the last frame came in.
uint32_t frameMs = 0;
int64_t frameSample = 0;

struct Scheduled {
    uint32_t at;  // millis()
    dance_moves::Move move;
};
constexpr int kMaxScheduled = 8;
Scheduled scheduled[kMaxScheduled];
int scheduledCount = 0;

struct Flash {
    uint32_t at;  // millis(): when the beat falls
    uint32_t beat;
};
constexpr int kMaxFlashes = 4;
Flash flashes[kMaxFlashes];
int flashCount = 0;

// The current flash, fading.
dance_moves::Light light{0, 0, 0, 0};
uint32_t lightAt = 0;
float mouth = 0;
uint32_t lastDrawn = 0;
bool dark = true;  // the LEDs are off and the mouth closed: nothing to redraw

bool due(uint32_t at, uint32_t now) { return int32_t(now - at) >= 0; }

void schedule(uint32_t at, const dance_moves::Move& m) {
    if (scheduledCount < kMaxScheduled) scheduled[scheduledCount++] = {at, m};
}

void ledsOff() {
    M5StackChan.showRgbColor(0, 0, 0);
}

void drawLights(uint32_t now) {
    if (now - lastDrawn < config::kDanceDrawMs) return;
    lastDrawn = now;
    const uint32_t since = now - lightAt;
    // Bright on the beat, then fades out over kDanceFlashMs.
    const float k = since >= config::kDanceFlashMs ? 0.0f : 1.0f - float(since) / config::kDanceFlashMs;
    // Each LED is an I2C write: once faded out, leave them be.
    if (k == 0 && dark) return;
    dark = k == 0;
    const uint8_t r = uint8_t(light.r * k), g = uint8_t(light.g * k), b = uint8_t(light.b * k);
    for (int i = 0; i < 12; i++) {
        const bool lit = i < 6 ? (light.sides & dance_moves::kLeft) : (light.sides & dance_moves::kRight);
        if (lit) M5StackChan.setRgbColor(i, r, g, b);
        else M5StackChan.setRgbColor(i, 0, 0, 0);
    }
    M5StackChan.refreshRgb();
    // The mouth closes with the light. While a speech plays, the speech has the mouth.
    if (!audio::isSpeaking()) screen::setMouth(mouth * k);
}

/// Turns an announced beat into moves and a flash at millis() times.
void plan(const BeatTracker::Beat& beat) {
    // The frame's last sample was heard about kDanceMicLatencyMs before it reached us.
    const int32_t fromFrameMs = int32_t((beat.at - frameSample) * 1000 / int64_t(config::kSampleRate));
    const uint32_t beatMs = frameMs + fromFrameMs - config::kDanceMicLatencyMs;
    const uint32_t periodMs = uint32_t(beat.period * 1000 / config::kSampleRate);

    dance_moves::Move moves[2];
    const int n = dance_moves::movesFor(beat.index, periodMs, moves);
    for (int i = 0; i < n; i++) schedule(beatMs + moves[i].offsetMs, moves[i]);
    if (flashCount < kMaxFlashes) flashes[flashCount++] = {beatMs, beat.index};
}

void showTempo() {
    const uint32_t bpm = tracker->locked() ? uint32_t(tracker->bpm() + 0.5f) : 0;
    if (bpm == shownBpm) return;
    // Small changes are the estimate wobbling; only show a real change.
    if (bpm && shownBpm && (bpm > shownBpm ? bpm - shownBpm : shownBpm - bpm) < 3) return;
    shownBpm = bpm;
    if (bpm) {
        char text[24];
        snprintf(text, sizeof text, "♪ %u", unsigned(bpm));
        screen::setBalloon(text);
    } else {
        screen::setBalloon(config::kDanceListeningText);
    }
}

}  // namespace

void start() {
    if (dancing) return;
    dancing = true;
    ended = false;
    startedAt = millis();
    lastBeatAt = 0;
    shownBpm = 0;
    scheduledCount = flashCount = 0;
    light = {0, 0, 0, 0};
    mouth = 0;
    dark = true;
    if (!tracker) tracker = BeatTracker::make(config::kSampleRate, config::kDanceLookaheadMs);
    tracker->reset();
    screen::setExpression("happy");
    screen::setBalloon(config::kDanceListeningText);
}

void stop() {
    if (!dancing) return;
    dancing = false;
    ended = false;
    scheduledCount = flashCount = 0;
    ledsOff();
    screen::setMouth(0);
    screen::setBalloon("");
    screen::setExpression("neutral");
    M5StackChan.Motion.move(0, dance_moves::kRestPitch, 300);
}

bool active() { return dancing; }

void micStarted() {
    if (!tracker) return;
    tracker->reset();
    frameSample = 0;
    frameMs = millis();
    // A gap in the sound (someone talked): the beats start over, the dance does not.
    scheduledCount = flashCount = 0;
    lastBeatAt = millis();  // the quiet stop counts from here
    shownBpm = UINT32_MAX;  // a speech may have used the balloon: show ours again
}

void push(const int16_t* samples, size_t count) {
    if (!dancing) return;
    tracker->push(samples, count);
    frameMs = millis();
    frameSample = tracker->now();
    BeatTracker::Beat beat;
    while (tracker->poll(beat)) {
        plan(beat);
        lastBeatAt = millis();
    }
}

void update() {
    if (!dancing) return;
    const uint32_t now = millis();

    // The moves that are due, oldest first, so that a late loop still ends where it should.
    for (;;) {
        int first = -1;
        for (int i = 0; i < scheduledCount; i++) {
            if (due(scheduled[i].at, now) && (first < 0 || int32_t(scheduled[i].at - scheduled[first].at) < 0))
                first = i;
        }
        if (first < 0) break;
        const dance_moves::Move& m = scheduled[first].move;
        M5StackChan.Motion.move(m.yaw, m.pitch, m.speed);
        scheduled[first] = scheduled[--scheduledCount];
    }
    for (int i = 0; i < flashCount;) {
        if (due(flashes[i].at, now)) {
            light = dance_moves::lightFor(flashes[i].beat);
            mouth = dance_moves::mouthFor(flashes[i].beat);
            lightAt = flashes[i].at;
            lastDrawn = 0;  // draw the beat now
            flashes[i] = flashes[--flashCount];
        } else {
            i++;
        }
    }
    drawLights(now);
    showTempo();

    // No beat for a while (the music stopped, or never started): stop by itself.
    const uint32_t since = lastBeatAt ? now - lastBeatAt : now - startedAt;
    if (!ended && !audio::isSpeaking() && since > config::kDanceQuietStopMs) ended = true;
}

bool takeEnded(End& why) {
    if (!dancing || !ended) return false;
    ended = false;
    why = End::Quiet;
    return true;
}

const char* endName(End why) {
    switch (why) {
        case End::Quiet: return "quiet";
        case End::Interrupted: return "interrupted";
        default: return "stopped";
    }
}

}  // namespace dance
