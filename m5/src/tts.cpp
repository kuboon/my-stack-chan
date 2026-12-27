#include "tts.h"

#include <algorithm>

#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "audio.h"
#include "config.h"
#include "mame_tts.h"
#include "pace.h"

namespace tts {
namespace {

/// Readings that mame-tts gets wrong.
constexpr const char* kWords[][2] = {
    {"Wi-Fi", "ワ'イファイ"},
    {"WiFi", "ワ'イファイ"},
};

struct Item {
    uint32_t session;
    char* text;  // null: the end of the speech
};

QueueHandle_t queue = nullptr;
SemaphoreHandle_t lock = nullptr;  // guards session, report and what they allow
uint32_t session = 0;              // of the speech being made; a new one makes older items stale
Report report;
bool hasReport = false;
volatile bool usable = false;

// The task's own.
mame_tts_t* engine = nullptr;
bool modelsInPsram = false;
Report making;
uint32_t makingSession = 0;
uint32_t speechStarted = 0;

struct Guard {
    Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(lock); }
};

uint32_t internalFree() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

const char* openEngine() {
    if (engine) return "";
    const uint32_t from = millis();
    const uint32_t internal = internalFree();
    mame_tts_config_t c = MAME_TTS_CONFIG_DEFAULT();
    // A copy of the models in PSRAM is faster to read than the flash, if there is room for it.
    modelsInPsram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= config::kTtsModelCopyMinFree;
    c.models_in_flash = !modelsInPsram;
    const mame_tts_err_t e = mame_tts_create(&c, &engine);
    if (e != MAME_TTS_OK) {
        log_w("tts: no engine (%s), internal free %u, psram free %u", mame_tts_error_name(e), unsigned(internal),
              unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
        return mame_tts_error_name(e);
    }
    for (const auto& w : kWords) mame_tts_add_word(engine, w[0], w[1]);
    log_i("tts: engine in %u ms, models in %s, internal free %u -> %u, psram free %u", unsigned(millis() - from),
          modelsInPsram ? "psram" : "flash", unsigned(internal), unsigned(internalFree()),
          unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return "";
}

void closeEngine() {
    mame_tts_destroy(engine);
    engine = nullptr;
}

/// One sentence on its way into the playback buffer.
struct Sentence {
    uint32_t session;
    uint32_t samples = 0;
    uint32_t firstAt = 0;   // millis() at its first sample
    uint32_t waited = 0;    // ms spent waiting for room in the buffer
    uint32_t yielded = 0;
    bool started = false;   // playback may run
};

bool write(void* user, const int16_t* pcm, size_t samples) {
    Sentence& s = *static_cast<Sentence*>(user);
    if (!s.samples) s.firstAt = millis();
    if (!making.audioMs && !s.samples) making.firstMs = millis() - speechStarted;
    s.samples += samples;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(pcm);
    size_t left = samples * 2;
    while (true) {
        {
            Guard g;
            // Dropped for another speech, or given up by audio::update().
            if (s.session != session || !audio::isSpeaking()) return false;
            const size_t took = audio::pushSpeech(data, left);
            data += took;
            left -= took;
            if (!s.started && (left || pace::mayStart(uint32_t(uint64_t(s.samples) * 1000 / MAME_TTS_SAMPLE_RATE),
                                                      millis() - s.firstAt))) {
                s.started = true;  // also when the buffer is full: only playing makes room
                audio::holdSpeech(false);
            }
        }
        if (!left) break;
        vTaskDelay(pdMS_TO_TICKS(20));
        s.waited += 20;
    }
    // This task keeps its core busy; let the idle task run, so that the watchdog is fed.
    if (millis() - s.yielded >= 50) {
        making.internalMin = std::min(making.internalMin, internalFree());
        vTaskDelay(1);
        s.yielded = millis();
    }
    return true;
}

void speak(uint32_t mySession, const char* text) {
    const uint32_t from = millis();
    const char* error = openEngine();
    if (*error) {
        making.error = error;
        return;
    }
    {
        Guard g;
        if (mySession != session) return;
        audio::holdSpeech(true);
    }
    mame_tts_options_t options = MAME_TTS_OPTIONS_DEFAULT();
    options.voice = config::kTtsVoice;
    options.pitch = config::kTtsPitch;
    options.speed = config::kTtsSpeed;
    options.english_as_kana = true;  // the voice (kome-tts) has no sounds of English
    Sentence s;
    s.session = mySession;
    s.yielded = from;
    const mame_tts_err_t e = mame_tts_speak(engine, text, &options, write, &s);
    {
        Guard g;
        if (mySession == session) audio::holdSpeech(false);
    }
    // A sentence of symbols only has nothing to say; that is no failure.
    if (e != MAME_TTS_OK && e != MAME_TTS_ERR_EMPTY && e != MAME_TTS_CANCELLED) making.error = mame_tts_error_name(e);
    making.audioMs += uint32_t(uint64_t(s.samples) * 1000 / MAME_TTS_SAMPLE_RATE);
    making.synthMs += millis() - from - s.waited;
}

void finish(uint32_t mySession) {
    making.modelsInPsram = modelsInPsram;
    log_i("tts: %u ms of speech in %u ms, first sample after %u ms, internal free at least %u%s%s",
          unsigned(making.audioMs), unsigned(making.synthMs), unsigned(making.firstMs), unsigned(making.internalMin),
          *making.error ? ", error: " : "", making.error);
    Guard g;
    if (mySession != session) return;
    report = making;
    hasReport = true;
    audio::endSpeech();
}

void taskMain(void*) {
    usable = !*openEngine();
    closeEngine();
    Item item;
    while (true) {
        // Without the end of a speech (the app went away), the engine goes after a while.
        if (!xQueueReceive(queue, &item, engine ? pdMS_TO_TICKS(config::kTtsKeepMs) : portMAX_DELAY)) {
            closeEngine();
            continue;
        }
        bool current;
        {
            Guard g;
            current = item.session == session;
        }
        if (current && item.session != makingSession) {
            makingSession = item.session;
            making = Report{};
            making.internalMin = internalFree();
            speechStarted = millis();
        }
        if (item.text) {
            if (current) speak(item.session, item.text);
            heap_caps_free(item.text);
        } else {
            if (current) finish(item.session);
            closeEngine();
        }
    }
}

void add(char* text) {
    Item item;
    {
        Guard g;
        item.session = session;
    }
    item.text = text;
    if (xQueueSend(queue, &item, pdMS_TO_TICKS(100)) == pdTRUE) return;
    log_w("tts: too many sentences are waiting; one is dropped");
    heap_caps_free(text);
}

}  // namespace

void begin() {
    lock = xSemaphoreCreateMutex();
    queue = xQueueCreate(32, sizeof(Item));
    if (!lock || !queue) return;
    // As the spoken commands' task: the stack in PSRAM, on core 0, which the main loop does not
    // use. The two never compute at the same time for long, as nothing is recorded during a speech.
    if (xTaskCreatePinnedToCoreWithCaps(taskMain, "tts", 12288, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS)
        log_w("tts: no task");
}

bool ready() { return usable; }

void startSpeech() {
    Guard g;
    session = session + 1;
    hasReport = false;
    audio::beginSpeech(MAME_TTS_SAMPLE_RATE);
}

void say(const char* text) {
    if (!usable || !text || !*text) return;
    const size_t n = strlen(text) + 1;
    char* copy = static_cast<char*>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM));
    if (!copy) return;
    memcpy(copy, text, n);
    add(copy);
}

void finishSpeech() { add(nullptr); }

void cancel() {
    if (!lock) return;
    Guard g;
    session = session + 1;
    hasReport = false;
}

bool takeReport(Report& out) {
    if (!lock) return false;
    Guard g;
    if (!hasReport) return false;
    out = report;
    hasReport = false;
    return true;
}

}  // namespace tts
