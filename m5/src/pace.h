// When a sentence that is still being made may start to play.
#pragma once

#include <cstdint>

namespace pace {

/// Sound made before a sentence starts: covers the pauses between the pieces the voice makes.
constexpr uint32_t kLeadMs = 300;
/// Computing time per playing time, in percent, up to which a sentence starts early. Above that,
/// it is made to its end first: a wait before a sentence is better than gaps inside it.
constexpr uint32_t kFastEnoughPercent = 90;

/// `madeMs` of sound came out in the `tookMs` since the sentence's first sample.
constexpr bool mayStart(uint32_t madeMs, uint32_t tookMs) {
    return madeMs >= kLeadMs && uint64_t(tookMs) * 100 <= uint64_t(madeMs) * kFastEnoughPercent;
}

}  // namespace pace
