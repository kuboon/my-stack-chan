// Host test of src/beat_tracker.cpp: made-up music at known tempos, silence and noise.
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "beat_tracker.h"

namespace {

constexpr int kRate = 16000;
constexpr double kPi = 3.14159265358979;
int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

/// Drums and a bass line at `bpm`, the first beat at `offset` seconds, with background noise.
/// Returns the samples; `beats` gets the beat times in samples.
std::vector<int16_t> music(double bpm, double seconds, double offset, std::vector<double>& beats,
                           unsigned seed, double noise = 0.02) {
    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0, 1);
    const size_t n = size_t(seconds * kRate);
    std::vector<double> s(n, 0);
    const double period = 60.0 / bpm;
    int beat = 0;
    for (double t = offset; t < seconds; t += period / 2, beat++) {
        size_t at = size_t(t * kRate);
        bool onBeat = beat % 2 == 0;
        if (onBeat) beats.push_back(t * kRate);
        int count = beat / 2;  // beats so far
        // Kick on every beat: a falling sine.
        if (onBeat) {
            double phase = 0;
            for (size_t i = 0; i < size_t(0.15 * kRate) && at + i < n; i++) {
                double u = double(i) / kRate;
                phase += 2 * kPi * (50 + 100 * std::exp(-u * 30)) / kRate;
                s[at + i] += 0.6 * std::exp(-u * 18) * std::sin(phase);
            }
        }
        // Snare on 2 and 4.
        if (onBeat && count % 2 == 1) {
            for (size_t i = 0; i < size_t(0.12 * kRate) && at + i < n; i++)
                s[at + i] += 0.3 * std::exp(-double(i) / kRate * 25) * gauss(rng);
        }
        // Hi-hat on every eighth, quieter off the beat.
        double prev = 0;
        for (size_t i = 0; i < size_t(0.04 * kRate) && at + i < n; i++) {
            double w = gauss(rng);
            s[at + i] += (onBeat ? 0.12 : 0.08) * std::exp(-double(i) / kRate * 80) * (w - prev);
            prev = w;
        }
    }
    // A bass note that changes every two beats, and noise.
    for (size_t i = 0; i < n; i++) {
        double t = double(i) / kRate;
        int bar = int(std::floor((t - offset) / (2 * period)));
        double f = (bar % 4 == 0 ? 55 : bar % 4 == 1 ? 65.4 : bar % 4 == 2 ? 73.4 : 49);
        s[i] += 0.15 * std::sin(2 * kPi * f * t) + noise * gauss(rng);
    }
    std::vector<int16_t> out(n);
    for (size_t i = 0; i < n; i++) out[i] = int16_t(std::max(-1.0, std::min(1.0, s[i])) * 32767);
    return out;
}

struct Run {
    std::vector<BeatTracker::Beat> beats;
    std::vector<float> lockedAt;  // seconds at which each beat was announced
    bool everLocked = false;
};

Run run(BeatTracker& tracker, const std::vector<int16_t>& samples) {
    Run r;
    for (size_t i = 0; i < samples.size(); i += 800) {
        size_t count = std::min<size_t>(800, samples.size() - i);
        tracker.push(samples.data() + i, count);
        BeatTracker::Beat b;
        while (tracker.poll(b)) {
            // Announced ahead of time, never after the beat.
            if (b.at < tracker.now() - 800) {
                std::printf("     late beat: at %lld, now %lld\n", (long long)b.at, (long long)tracker.now());
            }
            r.beats.push_back(b);
            r.lockedAt.push_back(float(tracker.now()) / kRate);
        }
        r.everLocked |= tracker.locked();
    }
    return r;
}

/// After `settle` seconds: the share of announced beats within `tolerance` s of a real beat, and the
/// share of real beats that got one.
void score(const Run& r, const std::vector<double>& truth, double settle, double end, double tolerance,
           double& precision, double& recall, double& meanError) {
    int hit = 0, total = 0;
    double errSum = 0;
    for (const auto& b : r.beats) {
        if (b.at < settle * kRate || b.at > end * kRate) continue;
        total++;
        double best = 1e9;
        for (double t : truth) best = std::min(best, std::fabs(t - double(b.at)));
        if (best <= tolerance * kRate) {
            hit++;
            // Signed error of the nearest.
            for (double t : truth)
                if (std::fabs(t - double(b.at)) == best) errSum += (double(b.at) - t) / kRate;
        }
    }
    int realTotal = 0, realHit = 0;
    for (double t : truth) {
        if (t < settle * kRate || t > end * kRate) continue;
        realTotal++;
        for (const auto& b : r.beats) {
            if (std::fabs(t - double(b.at)) <= tolerance * kRate) {
                realHit++;
                break;
            }
        }
    }
    precision = total ? double(hit) / total : 0;
    recall = realTotal ? double(realHit) / realTotal : 0;
    meanError = hit ? errSum / hit : 0;
}

/// `halfOk`: for fast music, half the tempo with every announced beat on a real one is right too
/// (people dance to it that way).
void tempo(double bpm, unsigned seed, bool halfOk = false) {
    std::vector<double> truth;
    auto samples = music(bpm, 30, 0.37, truth, seed);
    BeatTracker tracker;
    Run r = run(tracker, samples);
    double precision, recall, err;
    score(r, truth, 10, 29, 0.05, precision, recall, err);
    char what[128];
    std::snprintf(what, sizeof what, "%.0f BPM: tempo %.1f, %.0f%% on the beat, %.0f%% of beats, mean error %+.0f ms",
                  bpm, tracker.bpm(), precision * 100, recall * 100, err * 1000);
    bool full = std::fabs(tracker.bpm() - bpm) / bpm < 0.03 && precision > 0.9 && recall > 0.9;
    bool half = halfOk && std::fabs(tracker.bpm() - bpm / 2) / bpm < 0.015 && precision > 0.9 && recall > 0.45;
    check(full || half, what);
    // The first beat comes within 8 seconds.
    bool soon = !r.lockedAt.empty() && r.lockedAt.front() < 8;
    std::snprintf(what, sizeof what, "%.0f BPM: first beat announced at %.1f s", bpm,
                  r.lockedAt.empty() ? -1.0 : r.lockedAt.front());
    check(soon, what);
    // Beats count up one by one.
    bool counting = true;
    for (size_t i = 1; i < r.beats.size(); i++) {
        if (r.beats[i].index != r.beats[i - 1].index + 1 || r.beats[i].at <= r.beats[i - 1].at) counting = false;
    }
    check(counting, "beats count up and move forward");
}

}  // namespace

int main() {
    tempo(90, 1);
    tempo(100, 2);
    tempo(120, 3);
    tempo(128, 4);
    tempo(140, 5);
    tempo(150, 6);
    tempo(165, 12, true);  // 165 or 82.5, not 110 (one and a half beats)
    tempo(180, 13, true);

    {
        // Louder background (a room with people talking would be worse; this is a fan).
        std::vector<double> truth;
        auto samples = music(118, 30, 0.1, truth, 7, 0.08);
        BeatTracker tracker;
        Run r = run(tracker, samples);
        double precision, recall, err;
        score(r, truth, 10, 29, 0.05, precision, recall, err);
        char what[128];
        std::snprintf(what, sizeof what, "118 BPM with more noise: tempo %.1f, %.0f%% on the beat", tracker.bpm(),
                      precision * 100);
        check(std::fabs(tracker.bpm() - 118) < 4 && precision > 0.85, what);
    }

    {
        // Far from the speaker: a tenth as loud, over the same room noise.
        std::vector<double> truth;
        auto samples = music(124, 30, 0.3, truth, 12, 0.0);
        std::mt19937 rng(13);
        std::normal_distribution<double> gauss(0, 0.004 * 32767);
        for (auto& v : samples) v = int16_t(std::max(-32767.0, std::min(32767.0, v * 0.1 + gauss(rng))));
        BeatTracker tracker;
        Run r = run(tracker, samples);
        double precision, recall, err;
        score(r, truth, 10, 29, 0.05, precision, recall, err);
        char what[128];
        std::snprintf(what, sizeof what, "124 BPM from afar: tempo %.1f, %.0f%% on the beat", tracker.bpm(),
                      precision * 100);
        check(std::fabs(tracker.bpm() - 124) < 4 && precision > 0.85, what);
    }

    {
        // The song changes tempo: 100, then 132.
        std::vector<double> truthA, truthB;
        auto a = music(100, 20, 0.2, truthA, 8);
        auto b = music(132, 25, 0.05, truthB, 9);
        a.insert(a.end(), b.begin(), b.end());
        for (double& t : truthB) t += 20.0 * kRate;
        BeatTracker tracker;
        Run r = run(tracker, a);
        double precision, recall, err;
        score(r, truthB, 32, 44, 0.05, precision, recall, err);
        char what[128];
        std::snprintf(what, sizeof what, "100 then 132 BPM: tempo %.1f, %.0f%% on the beat after the change",
                      tracker.bpm(), precision * 100);
        check(std::fabs(tracker.bpm() - 132) < 4 && precision > 0.85, what);
    }

    {
        std::vector<int16_t> silence(kRate * 20, 0);
        BeatTracker tracker;
        Run r = run(tracker, silence);
        check(!r.everLocked && r.beats.empty(), "silence: no beat");
    }

    {
        std::mt19937 rng(10);
        std::normal_distribution<double> gauss(0, 0.1);
        std::vector<int16_t> noise(kRate * 20);
        for (auto& v : noise) v = int16_t(std::max(-1.0, std::min(1.0, gauss(rng))) * 32767);
        BeatTracker tracker;
        Run r = run(tracker, noise);
        char what[64];
        std::snprintf(what, sizeof what, "noise: no beat (%zu announced)", r.beats.size());
        check(r.beats.size() < 4, what);
    }

    {
        // Music, then it stops: the beats stop too.
        std::vector<double> truth;
        auto samples = music(120, 15, 0.2, truth, 11);
        samples.resize(samples.size() + kRate * 10, 0);
        BeatTracker tracker;
        Run r = run(tracker, samples);
        int after = 0;
        for (const auto& b : r.beats)
            if (b.at > 18 * kRate) after++;
        char what[64];
        std::snprintf(what, sizeof what, "music stops: %d beats 3 s after", after);
        check(after == 0 && !tracker.locked(), what);
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
