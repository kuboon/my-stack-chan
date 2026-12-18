// Finds the beat of music the microphone hears (web/server/docs/m5-firmware.md, "踊る").
//
// Every 16 ms of sound becomes one onset value (spectral flux: how much the spectrum grew). Every
// half second, the last six seconds of onsets give the tempo (autocorrelation, with a preference
// for about 120 BPM) and where the beats fall (a comb over the onsets). Beats are announced
// `lookahead` before they come, so that the head can start moving in time.
//
// Plain C++ without Arduino, so that it runs on the host (test/host/test_beat_tracker.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

class BeatTracker {
public:
    struct Beat {
        /// When the beat falls, in samples since reset(). Usually ahead of now().
        int64_t at;
        /// Counts the beats since the tempo was found, from 0.
        uint32_t index;
        /// The time between beats, in samples.
        double period;
        /// How periodic the onsets are, 0..1.
        float confidence;
    };

    explicit BeatTracker(uint32_t sampleRate = 16000, uint32_t lookaheadMs = 300);

    /// A tracker in PSRAM on the device (it and its tables take about 20 KB, which internal RAM
    /// cannot spare: the spoken-command model and mDNS need it at boot). Never freed.
    static BeatTracker* make(uint32_t sampleRate, uint32_t lookaheadMs);

    /// Memory for the tracker's large parts: PSRAM on the device, the heap on the host.
    static void* allocate(size_t bytes);

    /// Forgets everything: the next sample is sample 0. Call when the sound had a gap.
    void reset();

    /// 16-bit mono samples, in order.
    void push(const int16_t* samples, size_t count);

    /// The next beat announced, if any.
    bool poll(Beat& out);

    /// Samples pushed since reset().
    int64_t now() const { return processed_; }
    /// Whether a tempo has been found and beats are being announced.
    bool locked() const { return locked_; }
    /// The tempo, or 0 while not locked.
    float bpm() const;
    float confidence() const { return confidence_; }
    /// How loud the sound is, 0..1 (RMS of the last 16 ms, smoothed).
    float loudness() const { return loudness_; }
    /// The onset of the last 16 ms against the loudest recent one, 0..1. For flicker, not timing.
    float pulse() const { return pulse_; }

    static constexpr size_t kHop = 256;    // 16 ms at 16 kHz
    static constexpr size_t kFrame = 512;  // the FFT
    static constexpr size_t kHistory = 512;  // onsets kept, 8.2 s
    static constexpr size_t kWindow = 384;   // onsets analysed, 6.1 s
    static constexpr size_t kAnalyseEvery = 32;  // hops, 0.5 s
    static constexpr float kMinBpm = 65;
    static constexpr float kMaxBpm = 190;
    /// Below this, the analysis does not trust the tempo.
    static constexpr float kMinConfidence = 0.28f;
    /// Quieter than this (RMS, full scale 1) counts as silence.
    static constexpr float kSilence = 0.003f;

private:
    void hop();
    void analyse();
    void emit();
    float onsetAt(int64_t hopIndex) const;

    uint32_t sampleRate_;
    int64_t lookahead_;

    float frame_[kFrame];
    size_t filled_ = 0;
    int64_t processed_ = 0;

    float prevSpectrum_[kFrame / 2];
    bool havePrev_ = false;
    float onsets_[kHistory];
    int64_t hops_ = 0;
    float pulseMax_ = 1e-6f;
    float pulse_ = 0;
    float loudness_ = 0;

    bool locked_ = false;
    int misses_ = 0;
    double period_ = 0;  // samples
    double candidate_ = 0;  // the last analysis's period, while not locked
    float confidence_ = 0;
    double nextBeat_ = 0;  // samples
    int64_t lastEmitted_ = INT64_MIN;
    uint32_t index_ = 0;

    // The analysis's work space.
    float raw_[kWindow];
    float enhanced_[kWindow];
    float centred_[kWindow];

    static constexpr int kQueue = 4;
    Beat queue_[kQueue];
    int queued_ = 0;
};
