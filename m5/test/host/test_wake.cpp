// Host test of being called: the detector the firmware runs (src/wake_detector.*, with Koyori-CMD)
// on calls that the copy of mame-tts-esp32 speaks, and where a recording ends (end_of_speech.h).
// A synthetic voice in a quiet room: it shows that the parts fit, not how well a person is heard.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "end_of_speech.h"
#include "mame_tts.h"
#include "wake_detector.h"

#define CHECK(x)                                                     \
    do {                                                             \
        if (!(x)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1);                                            \
        }                                                            \
    } while (0)

using Pcm = std::vector<int16_t>;

static bool collect(void* user, const int16_t* pcm, size_t n) {
    auto& out = *static_cast<Pcm*>(user);
    out.insert(out.end(), pcm, pcm + n);
    return true;
}

static mame_tts_t* tts;

/// `text` spoken, at 16 kHz (from 24 kHz, through a short low-pass).
static Pcm say(const char* text, float pitch) {
    mame_tts_options_t o = MAME_TTS_OPTIONS_DEFAULT();
    o.voice = 1;
    o.pitch = pitch;
    Pcm in;
    CHECK(mame_tts_speak(tts, text, &o, collect, &in) == MAME_TTS_OK);
    Pcm out;
    constexpr int kHalf = 24;
    for (size_t i = 0; i * 3 / 2 < in.size(); i++) {
        const double at = i * 1.5;
        double sum = 0, weight = 0;
        for (int k = int(at) - kHalf; k <= int(at) + kHalf; k++) {
            if (k < 0 || k >= int(in.size())) continue;
            const double t = k - at, x = M_PI * t * 0.62;
            const double w = (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * (0.5 + 0.5 * std::cos(M_PI * t / (kHalf + 1)));
            sum += w * in[k];
            weight += w;
        }
        out.push_back(int16_t(sum / weight * 0.5));
    }
    return out;
}

/// The room before and after `sound`, faintly noisy.
static Pcm inRoom(const Pcm& sound, double before, double after) {
    static std::mt19937 random(1);
    std::normal_distribution<float> noise(0, 12);
    Pcm out(size_t(before * 16000), 0);
    out.insert(out.end(), sound.begin(), sound.end());
    out.resize(out.size() + size_t(after * 16000), 0);
    for (auto& s : out) s = int16_t(s + noise(random));
    return out;
}

/// How often `sound` wakes it, and how many frames went to the recognizer.
static int wakes(WakeDetector& d, const Pcm& sound, int* worked = nullptr) {
    int n = 0;
    for (size_t i = 0; i + WakeDetector::kFrame <= sound.size(); i += WakeDetector::kFrame) {
        WakeDetector::Heard h;
        if (d.push(sound.data() + i, h)) {
            std::printf("  heard %s %.2f%s\n", h.kana, h.score, h.woke ? " (woke)" : "");
            n += h.woke;
        }
        if (worked) *worked += d.awake();
    }
    return n;
}

static double endsAt(const Pcm& sound) {
    EndOfSpeech e;
    for (size_t i = 0; i + 800 <= sound.size(); i += 800)
        if (e.push(sound.data() + i, 800)) return (i + 800) / 16000.0;
    return -1;
}

static Pcm tone(double seconds) {
    Pcm out;
    for (int i = 0; i < seconds * 16000; i++) out.push_back(int16_t(4000 * std::sin(i * 2 * M_PI * 220 / 16000)));
    return out;
}

int main() {
    mame_tts_config_t c = MAME_TTS_CONFIG_DEFAULT();
    c.models_in_flash = true;
    CHECK(mame_tts_create(&c, &tts) == MAME_TTS_OK);

    static WakeDetector d;
    int worked = 0;
    CHECK(wakes(d, inRoom({}, 20, 0), &worked) == 0);
    CHECK(worked == 0);  // a quiet room costs no recognition

    // Called after a long quiet, more than once without a reset between.
    CHECK(wakes(d, inRoom(say("スタックちゃん", 0), 10, 2)) == 1);
    CHECK(wakes(d, inRoom(say("ねえ、スタックちゃん。", 0), 3, 2)) == 1);
    d.reset();
    CHECK(wakes(d, inRoom(say("スタックちゃん", 0), 1, 2)) == 1);

    // Other talk, a word much like it, and its name inside a sentence.
    for (const char* text : {"今日はとてもいい天気ですね。", "赤ちゃんがないてるよ。", "明日の朝、七時に起こして。",
                             "きのうスタックちゃんを新しくしました。"})
        CHECK(wakes(d, inRoom(say(text, 0), 1, 2)) == 0);
    mame_tts_destroy(tts);

    // The end of a recording: speech, then 0.8 s of quiet; a pause does not end it; nothing said.
    double at = endsAt(inRoom(tone(1), 0.3, 2));
    CHECK(at > 2.0 && at < 2.3);
    Pcm paused = inRoom(tone(0.8), 0.3, 0.4);
    const Pcm more = inRoom(tone(0.8), 0, 0.2);
    paused.insert(paused.end(), more.begin(), more.end());
    CHECK(endsAt(paused) < 0);
    at = endsAt(inRoom({}, 7, 0));
    CHECK(at >= 6 && at < 6.2);

    std::printf("wake: ok\n");
}
