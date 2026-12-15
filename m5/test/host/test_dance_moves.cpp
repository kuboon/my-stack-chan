// Host test of src/dance_moves.cpp: every move stays in the head's range, comes in time, and the
// styles and lights change as described.
#include <cstdio>
#include <initializer_list>

#include "dance_moves.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

}  // namespace

int main() {
    using namespace dance_moves;

    bool inRange = true, inTime = true, someMove = true;
    for (uint32_t periodMs : {316u, 400u, 500u, 600u, 923u}) {  // 190, 150, 120, 100, 65 BPM
        for (uint32_t beat = 0; beat < 64; beat++) {
            Move m[2];
            int n = movesFor(beat, periodMs, m);
            if (periodMs >= 400 && n == 0) someMove = false;
            for (int i = 0; i < n; i++) {
                if (m[i].yaw < -kYawLimit || m[i].yaw > kYawLimit || m[i].pitch < 0 || m[i].pitch > kPitchLimit ||
                    m[i].speed < 100 || m[i].speed > 1000)
                    inRange = false;
                // Sent no earlier than half a beat before, and within the beat (or two, when half time).
                int span = int(periodMs < 400 ? periodMs * 2 : periodMs);
                if (m[i].offsetMs < -span / 2 || m[i].offsetMs >= span) inTime = false;
            }
            if (n == 2 && m[1].offsetMs <= m[0].offsetMs) inTime = false;
        }
    }
    check(inRange, "moves stay in the head's range");
    check(inTime, "moves are sent around their beat, in order");
    check(someMove, "every beat moves at 150 BPM and slower");

    Move m[2];
    check(movesFor(1, 316, m) == 0 && movesFor(2, 316, m) > 0, "at 190 BPM a move takes two beats");

    check(styleOf(0) == Style::Nod && styleOf(7) == Style::Nod && styleOf(8) == Style::Sway &&
              styleOf(16) == Style::LookAround && styleOf(24) == Style::Bounce && styleOf(32) == Style::Nod,
          "the style changes every 8 beats");

    // Faster moves need more speed.
    check(speedFor(150) > speedFor(250) && speedFor(250) > speedFor(400) && speedFor(80) == 1000,
          "shorter moves are faster");

    Light a = lightFor(0), b = lightFor(1), c = lightFor(2), d = lightFor(4);
    check(a.sides == kBoth && b.sides == kRight && c.sides == kLeft, "the sides take turns, both on a bar's first beat");
    check(a.r == b.r && a.g == b.g && a.b == b.b && (a.r != d.r || a.g != d.g || a.b != d.b),
          "the colour changes every bar");
    check(mouthFor(0) > mouthFor(1), "the mouth opens wider on a bar's first beat");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
