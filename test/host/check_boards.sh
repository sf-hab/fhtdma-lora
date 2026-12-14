#!/bin/bash
# Compile check of every source file for every board, against the header stubs in
# stubs/ (no PlatformIO needed). Catches syntax and type errors, not link errors.
# Run from anywhere: test/host/check_boards.sh
cd "$(dirname "$0")/../.." || exit 1
fail=0
for b in "-DBOARD_HELTEC_V3" "-DBOARD_LORA32_V21" "-DBOARD_TBEAM" "-DBOARD_TBEAM -DTBEAM_SX1262" \
         "-DBOARD_E22_ESP32" "-DBOARD_XIAO_S3_WIO" "-DBOARD_HELTEC_V2"; do
  out=$(for f in src/*.cpp; do g++ -fsyntax-only -std=gnu++17 -Wall -DARDUINO $b -Itest/host/stubs -Iinclude -Isrc "$f" 2>&1; done | grep -E 'error|warning')
  if [ -n "$out" ]; then echo "$out"; fail=1; fi
  echo "== $b ${out:+FAILED}"
done
exit $fail
