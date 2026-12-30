#include "wake_detector.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint16_t kCall = 1;
constexpr const char* kReadings[] = {"すたっくちゃん", "ねえすたっくちゃん", "おおいすたっくちゃん"};

}  // namespace

WakeDetector::WakeDetector() {
    for (const char* reading : kReadings) engine_.add(kCall, reading);
    engine_.threshold(kThreshold);
    engine_.onResult(onResult, this);
}

void WakeDetector::reset() {
    leadNext_ = leadCount_ = 0;
    room_ = -1;
    open_ = false;
    quiet_ = 0;
}

void WakeDetector::onResult(const koyoricmd::Result& r, void* self) {
    auto& d = *static_cast<WakeDetector*>(self);
    if (r.confidence < kNearMiss || !d.out_) return;
    if (d.got_ && d.out_->score >= r.confidence) return;
    d.got_ = true;
    d.out_->woke = r.accepted;
    d.out_->score = r.confidence;
    // Whole kana only (3 bytes each).
    const size_t n = std::min(std::strlen(r.kana), (sizeof d.out_->kana - 1) / 3 * 3);
    std::memcpy(d.out_->kana, r.kana, n);
    d.out_->kana[n] = '\0';
}

bool WakeDetector::push(const int16_t* samples, Heard& out) {
    out_ = &out;
    got_ = false;

    float sum = 0;
    for (size_t i = 0; i < kFrame; i++) sum += float(samples[i]) * samples[i];
    const float level = std::sqrt(sum / kFrame);
    if (room_ < 0) room_ = level;
    const bool sound = level > std::max(room_ * kRatio, kMinLevel);
    // Follow the room while it is quiet, and slowly otherwise (a fan came on).
    room_ += (level - room_) * (sound ? 0.005f : 0.05f);

    if (!open_ && sound) {
        open_ = true;
        engine_.reset();
        for (int k = leadCount_; k > 0; k--)
            engine_.feed(lead_[(leadNext_ - k + kLeadFrames) % kLeadFrames], kFrame);
        leadCount_ = 0;
    }
    if (open_) {
        engine_.feed(samples, kFrame);
        quiet_ = sound ? 0 : quiet_ + 1;
        if (quiet_ >= kCloseFrames) open_ = false;
    }
    std::memcpy(lead_[leadNext_], samples, sizeof lead_[0]);
    leadNext_ = (leadNext_ + 1) % kLeadFrames;
    leadCount_ = std::min(leadCount_ + 1, kLeadFrames);

    out_ = nullptr;
    return got_;
}
