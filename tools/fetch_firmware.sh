#!/bin/sh
# SPDX-License-Identifier: MIT
# Fetch the community PPU microcode (not redistributed here) into firmware/.
set -eu
ref=${ZWRT_REF:-5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6}
out=${1:-"$(dirname "$0")/../firmware/community-mcode_intel.bin"}
mkdir -p "$(dirname "$out")"
curl -fsSL "https://raw.githubusercontent.com/fxfall/ZWRT/$ref/package/firmware/zte/flies/zx279133-npu.bin" -o "$out"
want=056da8ecb66d8aa13248eb974a87b81ad97d96507fc5c526edbe2b98cc992b40
got=$( (sha256sum "$out" 2>/dev/null || shasum -a 256 "$out") | cut -d" " -f1)
[ "$got" = "$want" ] || { echo "SHA-256 mismatch for $out" >&2; rm -f "$out"; exit 1; }
echo "$out: OK"
