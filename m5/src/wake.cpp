#include "wake.h"

#include <atomic>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <new>

#include "config.h"
#include "settings.h"
#include "wake_detector.h"

namespace wake {
namespace {

static_assert(WakeDetector::kFrame == config::kMicFrameSamples);

/// A microphone frame, with the listening it belongs to: a new one starts the detector afresh.
struct Frame {
    uint32_t session;
    int16_t samples[WakeDetector::kFrame];
};
constexpr uint32_t kFrames = 16;  // 0.8 s, for when other work holds the detector up
Frame* frames = nullptr;          // PSRAM
std::atomic<uint32_t> written{0};
std::atomic<uint32_t> taken{0};

struct Found {
    uint32_t session;
    Event event;
};
QueueHandle_t found = nullptr;
TaskHandle_t task = nullptr;
WakeDetector* detector = nullptr;  // PSRAM: 27 KB
volatile bool on = false;

// The main loop's.
uint32_t session = 0;
bool listening = false;
uint32_t dropped = 0;

void taskMain(void*) {
    uint32_t current = 0;
    uint64_t busyUs = 0, soundUs = 0;
    while (true) {
        if (taken.load() == written.load(std::memory_order_acquire)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
            continue;
        }
        const Frame& frame = frames[taken.load() % kFrames];
        if (frame.session != current) {
            current = frame.session;
            detector->reset();
        }
        const int64_t from = esp_timer_get_time();
        WakeDetector::Heard heard;
        const bool got = detector->push(frame.samples, heard);
        if (detector->awake()) {
            busyUs += esp_timer_get_time() - from;
            soundUs += WakeDetector::kFrame * 1000000ull / config::kSampleRate;
        }
        taken.fetch_add(1, std::memory_order_release);
        if (!got) continue;
        Found f{};
        f.session = current;
        f.event.woke = heard.woke;
        f.event.score = heard.score;
        memcpy(f.event.kana, heard.kana, sizeof f.event.kana);
        f.event.load = soundUs ? int(busyUs * 100 / soundUs) : 0;
        xQueueSend(found, &f, 0);
    }
}

}  // namespace

bool begin() {
    void* memory = heap_caps_aligned_alloc(alignof(WakeDetector), sizeof(WakeDetector), MALLOC_CAP_SPIRAM);
    frames = static_cast<Frame*>(heap_caps_malloc(sizeof(Frame) * kFrames, MALLOC_CAP_SPIRAM));
    found = xQueueCreate(4, sizeof(Found));
    if (!memory || !frames || !found) {
        log_e("wake: out of memory");
        return false;
    }
    detector = new (memory) WakeDetector();
    // Core 0 like the spoken commands, which never run at the same time; the stack is in PSRAM, as
    // internal RAM is short.
    if (xTaskCreatePinnedToCoreWithCaps(taskMain, "wake", 12288, nullptr, 2, &task, 0, MALLOC_CAP_SPIRAM) !=
        pdPASS) {
        log_e("wake: no task");
        return false;
    }
    on = settings::wake();
    return true;
}

bool ready() { return task != nullptr; }

bool enabled() { return on; }

void setEnabled(bool value) {
    on = value;
    settings::setWake(value);
}

void micStarted() {
    session++;
    listening = true;
}

void micStopped() {
    listening = false;
    if (dropped) log_w("wake: %u frames came too fast", unsigned(dropped));
    dropped = 0;
}

void push(const int16_t* samples, size_t count) {
    if (!task || !listening || count != WakeDetector::kFrame) return;
    const uint32_t at = written.load();
    if (at - taken.load(std::memory_order_acquire) >= kFrames) {
        dropped++;
        return;
    }
    frames[at % kFrames].session = session;
    memcpy(frames[at % kFrames].samples, samples, sizeof frames[0].samples);
    written.store(at + 1, std::memory_order_release);
    xTaskNotifyGive(task);
}

bool poll(Event& out) {
    Found f;
    while (found && xQueueReceive(found, &f, 0) == pdTRUE) {
        if (!listening || f.session != session) continue;  // heard before something else took over
        out = f.event;
        return true;
    }
    return false;
}

}  // namespace wake
