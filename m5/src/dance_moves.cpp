#include "dance_moves.h"

#include <algorithm>
#include <cmath>

namespace dance_moves {
namespace {

/// Faster than this between beats, a move takes two beats.
constexpr uint32_t kHalfTimeBelowMs = 400;

Move at(int yaw, int pitch, uint32_t travelMs, int arriveMs) {
    // Sent a little before it should arrive: the spring covers most of the way in `travelMs`, and
    // the head reads as "there" when about two thirds of the way.
    return {std::max(-kYawLimit, std::min(kYawLimit, yaw)), std::max(0, std::min(kPitchLimit, pitch)),
            speedFor(travelMs), arriveMs - int(travelMs * 2 / 3)};
}

}  // namespace

Style styleOf(uint32_t beat) { return Style((beat / 8) % 4); }

int speedFor(uint32_t ms) {
    // x(t) = 1 - (1 + wt) e^(-wt) reaches 90% at wt = 3.89; stiffness k = w^2 = 10 + (speed/1000)^2 * 640.
    const double t = std::max<uint32_t>(ms, 1) / 1000.0;
    const double w = 3.89 / t;
    const double k = w * w;
    if (k <= 10) return 100;
    int speed = int(std::lround(1000 * std::sqrt((k - 10) / 640)));
    return std::max(100, std::min(1000, speed));
}

int movesFor(uint32_t beat, uint32_t periodMs, Move out[2]) {
    uint32_t period = periodMs;
    uint32_t step = beat;  // which move of the style this is
    if (periodMs < kHalfTimeBelowMs) {
        if (beat % 2) return 0;
        period = periodMs * 2;
        step = beat / 2;
    }
    const int half = int(period / 2);
    // Two moves a beat (there and back) get less than half a beat each; one move gets more.
    const uint32_t quick = std::min<uint32_t>(period * 45 / 100, 260);
    const uint32_t slow = std::min<uint32_t>(period * 60 / 100, 360);
    const bool bar = step % 4 == 0;

    switch (styleOf(beat)) {
        case Style::Nod:
            out[0] = at(step % 2 ? -60 : 60, 0, quick, 0);
            out[1] = at(step % 2 ? -60 : 60, 320, quick, half);
            return 2;
        case Style::Sway:
            out[0] = at(step % 2 ? -350 : 350, 200, slow, 0);
            return 1;
        case Style::LookAround: {
            static const int kYaw[4] = {450, 0, -450, 0};
            static const int kPitch[4] = {380, 60, 380, 60};
            out[0] = at(kYaw[step % 4], kPitch[step % 4], slow, 0);
            return 1;
        }
        case Style::Bounce: {
            int yaw = (step / 2) % 2 ? -200 : 200;
            out[0] = at(yaw, 30, quick, 0);
            out[1] = at(yaw, bar ? 550 : 300, quick, half);
            return 2;
        }
    }
    return 0;
}

Light lightFor(uint32_t beat) {
    struct Rgb {
        uint8_t r, g, b;
    };
    static const Rgb kPalette[] = {
        {255, 60, 150}, {255, 110, 0}, {255, 210, 0}, {0, 220, 80}, {0, 170, 255}, {150, 0, 255},
    };
    const Rgb& c = kPalette[(beat / 4) % (sizeof kPalette / sizeof kPalette[0])];
    uint8_t sides = beat % 4 == 0 ? kBoth : beat % 2 ? kRight : kLeft;
    return {c.r, c.g, c.b, sides};
}

float mouthFor(uint32_t beat) { return beat % 4 == 0 ? 0.8f : 0.45f; }

}  // namespace dance_moves
