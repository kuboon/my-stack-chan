#include "beat_tracker.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

namespace {

constexpr size_t N = BeatTracker::kFrame;
constexpr float kPi = 3.14159265358979f;

/// A radix-2 FFT of N points, with the Hann window and tables made once.
struct Fft {
    float window[N];
    float cosT[N / 2];
    float sinT[N / 2];
    uint16_t reversed[N];
    float re[N];
    float im[N];

    Fft() {
        int bits = 0;
        while ((size_t(1) << bits) < N) bits++;
        for (size_t i = 0; i < N; i++) {
            window[i] = 0.5f - 0.5f * std::cos(2 * kPi * float(i) / float(N));
            size_t r = 0;
            for (int b = 0; b < bits; b++) r |= ((i >> b) & 1) << (bits - 1 - b);
            reversed[i] = uint16_t(r);
        }
        for (size_t i = 0; i < N / 2; i++) {
            cosT[i] = std::cos(2 * kPi * float(i) / float(N));
            sinT[i] = -std::sin(2 * kPi * float(i) / float(N));
        }
    }

    /// The magnitudes of bins 0..N/2-1 of the windowed frame.
    void magnitudes(const float* frame, float* out) {
        for (size_t i = 0; i < N; i++) {
            re[reversed[i]] = frame[i] * window[i];
            im[reversed[i]] = 0;
        }
        for (size_t len = 2; len <= N; len <<= 1) {
            size_t half = len / 2, step = N / len;
            for (size_t start = 0; start < N; start += len) {
                for (size_t k = 0; k < half; k++) {
                    float wr = cosT[k * step], wi = sinT[k * step];
                    size_t a = start + k, b = a + half;
                    float tr = re[b] * wr - im[b] * wi;
                    float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
        for (size_t i = 0; i < N / 2; i++) out[i] = std::sqrt(re[i] * re[i] + im[i] * im[i]);
    }
};

// In BeatTracker::allocate()'s memory, not static: 9 KB that internal RAM cannot spare.
Fft& fft() {
    static Fft* f = new (BeatTracker::allocate(sizeof(Fft))) Fft();
    return *f;
}

// The onsets look at bands spaced evenly on a log scale, about 50 Hz to 7 kHz, so that a kick
// drum in its few low bins counts as much as a hi-hat across hundreds.
constexpr int kBands = 24;

struct Bands {
    uint16_t first[kBands];
    uint16_t last[kBands];  // exclusive
    int count = 0;

    Bands() {
        const double lo = 50, hi = 7000, binHz = 16000.0 / N;
        int prev = 0;
        for (int b = 0; b < kBands; b++) {
            int start = std::max(prev, int(lo * std::pow(hi / lo, double(b) / kBands) / binHz));
            int end = int(lo * std::pow(hi / lo, double(b + 1) / kBands) / binHz);
            end = std::max(end, start + 1);
            first[count] = uint16_t(start);
            last[count] = uint16_t(end);
            count++;
            prev = end;
        }
    }
};

const Bands& bands() {
    static Bands b;
    return b;
}

}  // namespace

void* BeatTracker::allocate(size_t bytes) {
#ifdef ESP_PLATFORM
    if (void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
    void* p = std::malloc(bytes);
    if (!p) std::abort();
    return p;
}

BeatTracker* BeatTracker::make(uint32_t sampleRate, uint32_t lookaheadMs) {
    return new (allocate(sizeof(BeatTracker))) BeatTracker(sampleRate, lookaheadMs);
}

BeatTracker::BeatTracker(uint32_t sampleRate, uint32_t lookaheadMs)
    : sampleRate_(sampleRate), lookahead_(int64_t(lookaheadMs) * sampleRate / 1000) {
    fft();
    bands();
    reset();
}

void BeatTracker::reset() {
    std::memset(frame_, 0, sizeof frame_);
    std::memset(prevSpectrum_, 0, sizeof prevSpectrum_);
    std::memset(onsets_, 0, sizeof onsets_);
    filled_ = 0;
    processed_ = 0;
    havePrev_ = false;
    hops_ = 0;
    pulseMax_ = 1e-6f;
    pulse_ = 0;
    loudness_ = 0;
    locked_ = false;
    misses_ = 0;
    period_ = 0;
    candidate_ = 0;
    confidence_ = 0;
    nextBeat_ = 0;
    lastEmitted_ = INT64_MIN;
    index_ = 0;
    queued_ = 0;
}

float BeatTracker::bpm() const {
    return locked_ && period_ > 0 ? float(60.0 * sampleRate_ / period_) : 0;
}

void BeatTracker::push(const int16_t* samples, size_t count) {
    for (size_t i = 0; i < count; i++) {
        frame_[filled_++] = samples[i] / 32768.0f;
        processed_++;
        if (filled_ == kFrame) {
            hop();
            std::memmove(frame_, frame_ + kHop, (kFrame - kHop) * sizeof(float));
            filled_ = kFrame - kHop;
        }
    }
}

bool BeatTracker::poll(Beat& out) {
    if (!queued_) return false;
    out = queue_[0];
    for (int i = 1; i < queued_; i++) queue_[i - 1] = queue_[i];
    queued_--;
    return true;
}

float BeatTracker::onsetAt(int64_t hopIndex) const {
    if (hopIndex < 0 || hopIndex >= hops_ || hops_ - hopIndex > int64_t(kHistory)) return 0;
    return onsets_[hopIndex % kHistory];
}

void BeatTracker::hop() {
    // Loudness, from the newest hop.
    float sum = 0;
    for (size_t i = kFrame - kHop; i < kFrame; i++) sum += frame_[i] * frame_[i];
    float rms = std::sqrt(sum / kHop);
    loudness_ = 0.8f * loudness_ + 0.2f * rms;

    // Spectral flux on log magnitudes.
    float mag[kFrame / 2];
    fft().magnitudes(frame_, mag);
    float flux = 0;
    const Bands& bs = bands();
    for (int b = 0; b < bs.count; b++) {
        float energy = 0;
        for (int k = bs.first[b]; k < bs.last[b]; k++) energy += mag[k] * mag[k];
        float l = std::log1p(100.0f * std::sqrt(energy / (bs.last[b] - bs.first[b])));
        if (havePrev_) flux += std::max(0.0f, l - prevSpectrum_[b]);
        prevSpectrum_[b] = l;
    }
    havePrev_ = true;
    if (rms < kSilence) flux = 0;

    onsets_[hops_ % kHistory] = flux;
    hops_++;
    pulseMax_ = std::max(pulseMax_ * 0.998f, flux);
    pulse_ = std::min(1.0f, flux / pulseMax_);

    if (hops_ % kAnalyseEvery == 0) analyse();
    emit();
}

void BeatTracker::analyse() {
    const double fps = double(sampleRate_) / kHop;
    const int lMin = int(std::ceil(60.0 * fps / kMaxBpm));
    const int lMax = int(std::ceil(60.0 * fps / kMinBpm));
    // Four seconds at least, and room for twice the longest period.
    if (hops_ < int64_t(fps * 4) || hops_ < 2 * lMax + 8) return;

    const int n = int(std::min<int64_t>(kWindow, hops_));
    const int64_t first = hops_ - n;
    float* raw = raw_;
    float* e = enhanced_;
    float* x = centred_;
    for (int i = 0; i < n; i++) raw[i] = onsetAt(first + i);
    // Onsets above their neighbourhood (a quarter second each side), and those without their mean.
    double mean = 0;
    for (int i = 0; i < n; i++) {
        int a = std::max(0, i - 8), b = std::min(n - 1, i + 8);
        float s = 0;
        for (int j = a; j <= b; j++) s += raw[j];
        e[i] = std::max(0.0f, raw[i] - s / float(b - a + 1));
        mean += e[i];
    }
    mean /= n;
    // Smoothed a little, so that a period between two whole hops still shows.
    double r0 = 0;
    for (int i = 0; i < n; i++) {
        float a = e[std::max(0, i - 1)], b = e[i], c = e[std::min(n - 1, i + 1)];
        x[i] = float((a + 2 * b + c) / 4 - mean);
        r0 += double(x[i]) * x[i];
    }
    r0 /= n;

    bool good = r0 > 1e-9 && loudness_ >= kSilence;
    double rho[2 * 64 + 2] = {0};
    const int lTop = std::min(2 * lMax + 1, n - 1);
    if (good) {
        for (int l = 1; l <= lTop; l++) {
            // float, not double: the ESP32-S3 has no double-precision unit.
            float s = 0;
            for (int i = l; i < n; i++) s += x[i] * x[i - l];
            rho[l] = s / (n - l) / r0;
        }
    }

    // The period: autocorrelation, helped by its double, weighed toward 120 BPM.
    int best = 0;
    double bestScore = -1;
    for (int l = lMin; good && l <= lMax; l++) {
        double bpm = 60.0 * fps / l;
        double octaves = std::log2(bpm / 120.0) / 0.9;
        double w = std::exp(-0.5 * octaves * octaves);
        double twice = 0;
        for (int d = -1; d <= 1; d++)
            if (2 * l + d <= lTop) twice = std::max(twice, rho[2 * l + d]);
        // Its half too: a beat usually has something between, and a wrong period of one and a half
        // beats (a 3:2 error) has nothing at its half.
        double half = l % 2 ? std::max(rho[l / 2], rho[l / 2 + 1]) : rho[l / 2];
        double score = w * (rho[l] + 0.5 * twice + 0.25 * std::max(0.0, half));
        if (score > bestScore) {
            bestScore = score;
            best = l;
        }
    }
    float confidence = best ? float(std::max(0.0, std::min(1.0, rho[best]))) : 0;
    confidence_ = confidence;
    if (!good || confidence < kMinConfidence) {
        candidate_ = 0;
        if (++misses_ >= 3) locked_ = false;
        return;
    }
    misses_ = 0;

    double periodHops = best;
    {
        double a = rho[best - 1], b = rho[best], c = rho[best + 1];
        double d = a - 2 * b + c;
        if (d < 0) periodHops += std::max(-0.5, std::min(0.5, 0.5 * (a - c) / d));
    }

    // The phase: the comb of that period that collects the most onsets, recent ones counting more.
    const int phases = int(std::ceil(periodHops));
    double bestComb = -1;
    int bestPhase = 0;
    double comb[128] = {0};
    for (int phase = 0; phase < phases && phase < 128; phase++) {
        double s = 0, weight = 1;
        for (double pos = n - 1 - phase; pos >= 0; pos -= periodHops, weight *= 0.85) {
            int i = int(pos);
            double f = pos - i;
            s += weight * (e[i] * (1 - f) + (i + 1 < n ? e[i + 1] * f : 0));
        }
        comb[phase] = s;
        if (s > bestComb) {
            bestComb = s;
            bestPhase = phase;
        }
    }
    double phase = bestPhase;
    if (bestPhase > 0 && bestPhase + 1 < phases) {
        double a = comb[bestPhase - 1], b = comb[bestPhase], c = comb[bestPhase + 1];
        double d = a - 2 * b + c;
        if (d < 0) phase += std::max(-0.5, std::min(0.5, 0.5 * (a - c) / d));
    }
    // An onset at hop h belongs to the frame ending at its newest sample: the sound that grew the
    // spectrum came in with the last hop. Its time is the middle of that hop.
    const double period = periodHops * kHop;
    const double beatHop = double(hops_ - 1) - phase;
    const double beat = double(kFrame) - kHop / 2.0 + beatHop * kHop;

    if (!locked_) {
        // Two analyses in a row that agree, so that noise does not start a dance.
        bool agree = candidate_ > 0 && std::fabs(period - candidate_) / candidate_ < 0.06;
        candidate_ = period;
        if (!agree) return;
        locked_ = true;
        period_ = period;
        index_ = 0;
        double next = beat;
        while (next < double(processed_)) next += period_;
        nextBeat_ = next;
    } else {
        if (std::fabs(period - period_) / period_ > 0.06) period_ = period;
        else period_ = 0.75 * period_ + 0.25 * period;
        double k = std::round((nextBeat_ - beat) / period_);
        double err = beat + k * period_ - nextBeat_;
        nextBeat_ += std::fabs(err) > 0.3 * period_ ? err : 0.4 * err;
    }
    while (lastEmitted_ != INT64_MIN && nextBeat_ < double(lastEmitted_) + 0.5 * period_) nextBeat_ += period_;
}

void BeatTracker::emit() {
    while (locked_ && double(processed_ + lookahead_) >= nextBeat_) {
        if (nextBeat_ < double(processed_) - period_ / 2) {
            nextBeat_ += period_;  // too late to be of use
            continue;
        }
        if (queued_ < kQueue) {
            queue_[queued_++] = {int64_t(std::llround(nextBeat_)), index_, period_, confidence_};
        }
        index_++;
        lastEmitted_ = int64_t(std::llround(nextBeat_));
        nextBeat_ += period_;
    }
}
