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

# Regenerate the golden files from the current binary (review the diff before committing).
rm -rf "$golden/asm" "$golden/ppuc" "$golden/traces" "$golden/packs" "$golden/conformance" \
	"$golden/liveness" "$golden/whole"
asm_inputs | while IFS= read -r file; do
	capture "$golden/asm/$file" "$cbin" as "$file" --forward-only --format json
done
cc_inputs | while IFS= read -r file; do
	capture "$golden/ppuc/$file" "$cbin" cc "$file" --emit-asm
done
mkdir -p "$golden/traces" "$golden/packs" "$golden/conformance"
for file in tests/fixtures/traces/*.txt; do
	name=$(basename "$file" .txt)
	"$cbin" trace-view "$file" >"$golden/traces/$name.txt"
	"$cbin" trace-view "$file" --html "$golden/traces/$name.html" 2>/dev/null
done
"$cbin" pack examples/asm/port_drop.asm --hook 935 -o "$golden/packs/port_drop_asm.bin" >/dev/null
"$cbin" pack examples/ppuc/port_drop.c --hook 935 -o "$golden/packs/port_drop_c.bin" >/dev/null
"$cbin" conformance --dry-run >"$golden/conformance/dry-run.asm"
if [ -f "$firmware" ]; then
	mkdir -p "$golden/whole" "$golden/liveness"
	tmp=$(mktemp -d)
	"$cbin" dis "$firmware" --container --format asm >"$tmp/image.asm"
	hash_file "$tmp/image.asm" >"$golden/whole/community.dis.sha256"
	"$cbin" as "$tmp/image.asm" --origin 0 --no-hazard-check --no-control-flow-check \
		--format bin >"$tmp/image.bin"
	hash_file "$tmp/image.bin" >"$golden/whole/community.round.sha256"
	"$cbin" liveness --binary "$firmware" --hw-observations data/hw-semantics.json \
		--out "$golden/liveness/community.json" >/dev/null
	rm -rf "$tmp"
fi
echo "golden files regenerated"
