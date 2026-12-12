#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$root"
cbin=${PPU_BIN:-$root/ppu}
golden=tests/golden
firmware=firmware/community-mcode_intel.bin

hash_file() {
	if command -v sha256sum >/dev/null 2>&1; then
		sha256sum "$1" | awk '{print $1}'
	else
		shasum -a 256 "$1" | awk '{print $1}'
	fi
}

asm_inputs() {
	find examples/asm tests/fixtures/upstream -name '*.asm' -type f | sort
}

cc_inputs() {
	find examples/ppuc -name '*.c' -type f | sort
}

# run CMD... and capture stdout, stderr and the exit status under PREFIX
capture() {
	prefix=$1
	shift
	mkdir -p "$(dirname "$prefix")"
	set +e
	"$@" >"$prefix.out" 2>"$prefix.err"
	echo $? >"$prefix.rc"
	set -e
}

tmp=$(mktemp -d /tmp/ppu-golden-check.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
fail() {
	echo "GOLDEN FAIL: $*" >&2
	exit 1
}

same() {
	for part in out err rc; do
		cmp -s "$1.$part" "$2.$part" || fail "$3 ($part)"
	done
}

count=0
for file in $(asm_inputs); do
	capture "$tmp/asm/$file" "$cbin" as "$file" --forward-only --format json
	same "$tmp/asm/$file" "$golden/asm/$file" "$file"
	count=$((count + 1))
done
for file in $(cc_inputs); do
	capture "$tmp/ppuc/$file" "$cbin" cc "$file" --emit-asm
	same "$tmp/ppuc/$file" "$golden/ppuc/$file" "$file"
	count=$((count + 1))
done
for file in tests/fixtures/traces/*.txt; do
	name=$(basename "$file" .txt)
	"$cbin" trace-view "$file" >"$tmp/trace.txt"
	cmp -s "$tmp/trace.txt" "$golden/traces/$name.txt" || fail "$name text"
	"$cbin" trace-view "$file" --html "$tmp/trace.html" 2>/dev/null
	cmp -s "$tmp/trace.html" "$golden/traces/$name.html" || fail "$name HTML"
	count=$((count + 1))
done
"$cbin" pack examples/asm/port_drop.asm --hook 935 -o "$tmp/a.bin" >/dev/null
cmp -s "$tmp/a.bin" "$golden/packs/port_drop_asm.bin" || fail "asm pack"
"$cbin" pack examples/ppuc/port_drop.c --hook 935 -o "$tmp/c.bin" >/dev/null
cmp -s "$tmp/c.bin" "$golden/packs/port_drop_c.bin" || fail "ppuc pack"
"$cbin" conformance --dry-run >"$tmp/conformance.asm"
cmp -s "$tmp/conformance.asm" "$golden/conformance/dry-run.asm" || fail "conformance dry-run"
count=$((count + 3))
if [ -f "$firmware" ] && [ -d "$golden/whole" ]; then
	"$cbin" dis "$firmware" --container --format asm >"$tmp/image.asm"
	[ "$(hash_file "$tmp/image.asm")" = "$(cat "$golden/whole/community.dis.sha256")" ] ||
		fail "whole-image disassembly"
	"$cbin" as "$tmp/image.asm" --origin 0 --no-hazard-check --no-control-flow-check \
		--format bin >"$tmp/image.bin"
	[ "$(hash_file "$tmp/image.bin")" = "$(cat "$golden/whole/community.round.sha256")" ] ||
		fail "whole-image reassembly"
	"$cbin" liveness --binary "$firmware" --hw-observations data/hw-semantics.json \
		--out "$tmp/liveness.json" >/dev/null
	cmp -s "$tmp/liveness.json" "$golden/liveness/community.json" || fail "liveness"
	echo "golden: $count checks plus whole-image round trip and liveness: PASS"
else
	echo "golden: $count checks: PASS (fetch the microcode with tools/fetch_firmware.sh for the whole-image checks)"
fi
