#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
  printf 'Usage: bash %s PATH_TO_DEDICATED_ZWRT_CHECKOUT [PATCH]\n' "$0" >&2
  exit 2
fi

lab_dir=$(cd "$(dirname "$0")" && pwd)
lab_patch=${2:-"$lab_dir/ppu-lab-debugfs.patch"}
if [[ "$lab_patch" != /* ]]; then
  lab_patch="$(pwd)/$lab_patch"
fi
if [[ ! -f "$lab_patch" ]]; then
  printf 'PPU lab patch not found: %s\n' "$lab_patch" >&2
  exit 1
fi

source_ref=${SG350H_ZWRT_REF:-5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6}
cd "$1"
if [[ $(git rev-parse HEAD) != "$source_ref" ]]; then
  printf 'The PPU lab image expects ZWRT commit %s\n' "$source_ref" >&2
  exit 1
fi


patch_target=target/linux/zte/patches-7.3/799-net-zx279133-ppu-lab-debugfs.patch
patch_changed=0
# A previous build_ppu_user_image.sh run leaves its own kernel patch here; the
# two patches must never be applied together.
user_slot_patch=target/linux/zte/patches-7.3/799-net-zx279133-ppu-user-slot.patch
if [[ -f "$user_slot_patch" ]]; then
  rm -f "$user_slot_patch"
  patch_changed=1
fi
if ! cmp -s "$lab_patch" "$patch_target"; then
  cp "$lab_patch" "$patch_target"
  patch_changed=1
fi
if ! cmp -s "$lab_patch" "$patch_target"; then
  printf 'Failed to install the PPU lab kernel patch exactly.\n' >&2
  exit 1
fi
patch_sha=$(sha256sum "$lab_patch" | cut -d' ' -f1)
run_pc=$(awk '/^\+#define[[:space:]]+ZX279133_PPU_LAB_RUN_PC[[:space:]]+/ { print $3; exit }' "$lab_patch")
check_abi2=0
if [[ -z "$run_pc" ]] && grep -Fq 'abi=2' "$lab_patch"; then
  check_abi2=1
fi

source_matches_patch() {
  local source_file=$1

  [[ -f "$source_file" ]] || return 1
  if [[ -n "$run_pc" ]]; then
    awk -v expected="$run_pc" \
      '$1 == "#define" && $2 == "ZX279133_PPU_LAB_RUN_PC" && $3 == expected { found = 1 } END { exit !found }' \
      "$source_file"
  elif (( check_abi2 )); then
    grep -Fq 'abi=2' "$source_file"
  else
    return 0
  fi
}

./scripts/feeds update -a
./scripts/feeds install -a
cp "$lab_dir/lab.config" .config
mkdir -p files/etc
printf 'SG350H %s\nZWRT commit %s\n%s sha256 %s\n' \
  "${SG350H_LAB_LABEL:-PPU lab}" "$source_ref" "$(basename "$lab_patch")" "$patch_sha" \
  > files/etc/sg350h-lab-build
make defconfig
grep -Fxq 'CONFIG_TARGET_zte_zx279133_DEVICE_star_sg350h=y' .config
grep -Fxq 'CONFIG_TARGET_ROOTFS_INITRAMFS=y' .config
if grep -Fxq 'CONFIG_KERNEL_MTD_PARTITIONED_MASTER=y' .config; then
  printf 'The PPU lab image must hide the writable whole-chip MTD master.\n' >&2
  exit 1
fi

kernel_source=
for candidate in build_dir/target-*/linux-zte_zx279133/linux-[0-9]*; do
  [[ -d "$candidate" ]] || continue
  if [[ -n "$kernel_source" ]]; then
    printf 'Multiple prepared ZX279133 kernel trees found.\n' >&2
    exit 1
  fi
  kernel_source=$candidate
done

clean_kernel=$patch_changed
if [[ -n "$kernel_source" ]] &&
   ! source_matches_patch "$kernel_source/drivers/net/ethernet/zte/zx279133-np.c"; then
  clean_kernel=1
fi

build_stamp=$(mktemp)
jobs=${SG350H_BUILD_JOBS:-8}
# Keep the repo patch byte-identical. Recount only its hunk headers while all
# other kernel patches continue through OpenWrt's normal patch runner.
wrapper_dir=$(mktemp -d)
trap 'rm -rf "$wrapper_dir"' EXIT
SG350H_ORIGINAL_KPATCH="$(pwd)/scripts/patch-kernel.sh"
export SG350H_ORIGINAL_KPATCH
cat > "$wrapper_dir/kpatch" <<'WRAPPER'
#!/bin/sh
set -eu

targetdir=$1
patchdir=$2
original=${SG350H_ORIGINAL_KPATCH:?}
for patchfile in "$patchdir"/*; do
  [ -f "$patchfile" ] || continue
  case "$patchfile" in
    */799-net-zx279133-ppu-lab-debugfs.patch)
      case "$patchfile" in
        /*) ;;
        *) patchfile="$(pwd)/$patchfile" ;;
      esac
      printf 'Applying %s using git apply --recount\n' "$patchfile"
      (cd "$targetdir" && git apply --recount "$patchfile")
      ;;
    *)
      "$original" "$targetdir" "$patchdir" "${patchfile##*/}"
      ;;
  esac
done
WRAPPER
chmod +x "$wrapper_dir/kpatch"

make -j"$jobs" download
if (( clean_kernel )); then
  make target/linux/clean
fi
make -j"$jobs" KPATCH="$wrapper_dir/kpatch"

kernel_source=
for candidate in build_dir/target-*/linux-zte_zx279133/linux-[0-9]*; do
  [[ -d "$candidate" ]] || continue
  if [[ -n "$kernel_source" ]]; then
    printf 'Multiple prepared ZX279133 kernel trees found.\n' >&2
    exit 1
  fi
  kernel_source=$candidate
done
if [[ -z "$kernel_source" ]] ||
   ! source_matches_patch "$kernel_source/drivers/net/ethernet/zte/zx279133-np.c"; then
  printf 'The prepared kernel does not match the selected PPU lab patch.\n' >&2
  exit 1
fi
if [[ -n "$run_pc" ]]; then
  printf 'RUN_PC check: ZX279133_PPU_LAB_RUN_PC %s\n' "$run_pc"
elif (( check_abi2 )); then
  printf 'ABI check: abi=2\n'
fi

# Upstream renamed images (immortalwrt-* -> zwrt-*); take the newest one and
# require that this build produced it.
output=$(ls -t "$(pwd)"/bin/targets/zte/zx279133/*star_sg350h-initramfs.itb 2>/dev/null | head -1)
if [[ -z "$output" || ! "$output" -nt "$build_stamp" ]]; then
  printf 'PPU lab image was not produced by this build.\n' >&2
  exit 1
fi
if [[ ! -f "$output" ]]; then
  printf 'PPU lab image was not created: %s\n' "$output" >&2
  exit 1
fi
printf 'PPU lab image: %s\n' "$output"
