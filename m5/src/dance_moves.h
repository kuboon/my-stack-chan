// What the StackChan does on each beat: the head, the LEDs and the mouth (web/server/docs/
// m5-firmware.md, "踊る"). The style changes every two bars (8 beats): nodding, swaying, looking
// around, bouncing. Above 150 BPM a move takes two beats, so that the servos keep up.
//
// Plain C++ without Arduino, so that it runs on the host (test/host/test_dance_moves.cpp).
#pragma once

#include <cstdint>

namespace dance_moves {

// Servo units are 0.1 degree. Yaw is 0 straight ahead (+ left); pitch 0 is level, up to 900.
constexpr int kYawLimit = 1200;
constexpr int kPitchLimit = 900;
constexpr int kRestPitch = 150;

/// A head move, `offsetMs` from the beat (it should arrive then; negative is before it).
struct Move {
    int yaw;
    int pitch;
    int speed;  // StackChan-BSP's 0..1000
    int offsetMs;
};

enum class Style { Nod, Sway, LookAround, Bounce };

/// The style of beat `beat` (counted from 0 since the tempo was found).
Style styleOf(uint32_t beat);

/// The moves of beat `beat`, at `periodMs` between beats. Returns how many (0..2) went to `out`.
int movesFor(uint32_t beat, uint32_t periodMs, Move out[2]);

/// StackChan-BSP's speed that brings the head most of the way in `ms` (its servos follow a
/// critically damped spring whose stiffness grows with the square of the speed).
int speedFor(uint32_t ms);

/// Which LEDs light on the beat: 0-5 are on the left, 6-11 on the right.
enum Side : uint8_t { kLeft = 1, kRight = 2, kBoth = 3 };

struct Light {
    uint8_t r, g, b;
    uint8_t sides;
};

/// The flash of beat `beat`. The colour changes every bar; the sides take turns, both on the
/// first beat of a bar.
Light lightFor(uint32_t beat);

/// How wide the mouth opens on beat `beat`, 0..1 (wider on the first beat of a bar).
float mouthFor(uint32_t beat);

}  // namespace dance_moves
