#!/bin/sh
# Builds and runs the host tests (needs a C++17 compiler and libmbedtls-dev).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
c++ -std=c++17 -Wall -Wextra -I"$here/../../src" "$here/test_pairing.cpp" "$here/../../src/pairing_crypto.cpp" \
  -lmbedcrypto -o "$out/test_pairing"
"$out/test_pairing" "$here/../vectors/vectors.json"
c++ -std=c++17 -Wall -Wextra -I"$here/../../src" "$here/test_actions.cpp" "$here/../../src/action_pieces.cpp" \
  -o "$out/test_actions"
"$out/test_actions"
c++ -std=c++17 -Wall -Wextra -I"$here/../../src" "$here/test_ota_signature.cpp" "$here/../../src/ota_signature.cpp" \
  -lmbedcrypto -o "$out/test_ota_signature"
"$out/test_ota_signature"
c++ -std=c++17 -O2 -Wall -Wextra -I"$here/../../src" "$here/test_beat_tracker.cpp" "$here/../../src/beat_tracker.cpp" \
  -o "$out/test_beat_tracker"
"$out/test_beat_tracker"
c++ -std=c++17 -Wall -Wextra -I"$here/../../src" "$here/test_dance_moves.cpp" "$here/../../src/dance_moves.cpp" \
  -o "$out/test_dance_moves"
"$out/test_dance_moves"
# The copy of mame-tts-esp32, compiled for this computer (its plain C++ kernels).
tts="$here/../../lib/mame-tts-esp32/src"
cc -O1 -c "$tts/mame_models.c" -o "$out/mame_models.o"
c++ -std=c++17 -O2 -Wall -Wextra -I"$here/../../src" -I"$tts" "$here/test_tts.cpp" "$tts/mame_tts.cpp" \
  "$tts"/internal/*.cpp "$out/mame_models.o" -o "$out/test_tts"
"$out/test_tts"
# The copy of Koyori-CMD, as the firmware uses it, on what that voice says.
cmd="$here/../../lib/koyori-cmd/src"
c++ -std=gnu++17 -O2 -ffp-contract=off -Wall -Wextra -I"$here/../../src" -isystem "$cmd" -I"$tts" "$here/test_wake.cpp" \
  "$here/../../src/wake_detector.cpp" "$cmd/KoyoriCMD.cpp" "$tts/mame_tts.cpp" "$tts"/internal/*.cpp \
  "$out/mame_models.o" -o "$out/test_wake"
"$out/test_wake"
