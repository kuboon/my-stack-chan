// Host test of the StackChan's own voice: when a sentence may start to play (src/pace.h), and that
// the copy of mame-tts-esp32 (lib/mame-tts-esp32) reads and speaks with the firmware's settings.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "config.h"
#include "mame_tts.h"
#include "pace.h"

#define CHECK(x)                                                     \
    do {                                                             \
        if (!(x)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1);                                            \
        }                                                            \
    } while (0)

static bool collect(void* user, const int16_t* pcm, size_t n) {
    auto& out = *static_cast<std::vector<int16_t>*>(user);
    out.insert(out.end(), pcm, pcm + n);
    return true;
}

int main() {
    CHECK(!pace::mayStart(299, 10));   // too little sound yet
    CHECK(pace::mayStart(300, 200));   // made faster than it plays
    CHECK(!pace::mayStart(300, 300));  // slower: the whole sentence first
    CHECK(!pace::mayStart(5000, 6000));
    CHECK(pace::mayStart(5000, 4000));

    mame_tts_config_t c = MAME_TTS_CONFIG_DEFAULT();
    c.models_in_flash = true;
    mame_tts_t* t = nullptr;
    CHECK(mame_tts_create(&c, &t) == MAME_TTS_OK);
    CHECK(mame_tts_add_word(t, "Wi-Fi", "ワ'イファイ") == MAME_TTS_OK);
    char kana[256];
    CHECK(mame_tts_reading(t, "家のWi-Fiにつなぎます。", kana, sizeof kana) > 0);
    CHECK(std::strstr(kana, "ワ'イファイ"));

    mame_tts_options_t o = MAME_TTS_OPTIONS_DEFAULT();
    o.voice = config::kTtsVoice;
    o.pitch = config::kTtsPitch;
    o.speed = config::kTtsSpeed;
    o.english_as_kana = true;
    int highest = 0;  // the voice knows the 56 symbols of Japanese
    o.user = &highest;
    o.on_sentence = [](void* user, const mame_tts_sentence_t* s) {
        for (size_t i = 0; i < s->count; i++) *static_cast<int*>(user) = std::max(*static_cast<int*>(user), int(s->ids[i]));
    };
    std::vector<int16_t> pcm;
    CHECK(mame_tts_speak(t, "こんにちは！ぼくはスタックちゃん。", &o, collect, &pcm) == MAME_TTS_OK);
    const double seconds = double(pcm.size()) / MAME_TTS_SAMPLE_RATE;
    int peak = 0;
    for (int16_t s : pcm) peak = std::max(peak, std::abs(int(s)));
    CHECK(seconds > 1.5 && seconds < 5);
    CHECK(peak > 3000);
    CHECK(mame_tts_speak(t, "Hello! How are you? iPadでYouTubeを見る。", &o, collect, &pcm) == MAME_TTS_OK);
    CHECK(highest > 0 && highest < 56);
    // Symbols only: nothing to say, which the firmware does not take for a failure.
    CHECK(mame_tts_speak(t, "……", &o, collect, &pcm) != MAME_TTS_ERR_MEMORY);
    std::printf("tts: ok (%.2f s, peak %d, %s)\n", seconds, peak, kana);
    mame_tts_destroy(t);
}
