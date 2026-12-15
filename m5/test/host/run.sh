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
