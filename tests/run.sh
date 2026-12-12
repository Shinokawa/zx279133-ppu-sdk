#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
cd "$(dirname "$0")/.."
export PPU_DATA="${PPU_DATA:-$PWD/data}"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"
./tests/test_core

./tests/diff/ppuc_cases tests/diff/data/ppuc-cases.json
./tests/diff/sdk_cases tests/diff/data/sdk-cases.json
./tests/conformance_sim data/conformance-cases.json tests/data/hw-context-561.json
./ppu test tests/programs/*.test
./tests/golden/check.sh
