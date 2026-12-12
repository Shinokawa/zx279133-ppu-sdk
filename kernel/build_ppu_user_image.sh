#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 || $# -gt 3 ]]; then
  printf 'Usage: bash %s PATH_TO_DEDICATED_ZWRT_CHECKOUT [PATCH] [USER_PROGRAM]\n' "$0" >&2
  exit 2
fi
if [[ $(id -u) -eq 0 ]]; then
  printf 'Run this build as a normal user, not root.\n' >&2
  exit 1
fi

repo_dir=$(cd "$(dirname "$0")" && pwd)
user_patch=${2:-"$repo_dir/ppu-user-slot.patch"}
user_program=${3:-${SG350H_PPU_USER_BIN:-}}
if [[ "$user_patch" != /* ]]; then
  user_patch="$(pwd)/$user_patch"
fi
if [[ ! -f "$user_patch" ]]; then
  printf 'PPU user-slot patch not found: %s\n' "$user_patch" >&2
  exit 1
fi
if [[ -n "$user_program" && ! -f "$user_program" ]]; then
  printf 'PPU user program not found: %s\n' "$user_program" >&2
  exit 1
fi

source_ref=${SG350H_ZWRT_REF:-5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6}
cd "$1"
if [[ $(git rev-parse HEAD) != "$source_ref" ]]; then
  printf 'The PPU user-slot image expects ZWRT commit %s\n' "$source_ref" >&2
  exit 1
fi

lab_patch=target/linux/zte/patches-7.3/799-net-zx279133-ppu-lab-debugfs.patch
lab_patch_disabled_path=target/linux/zte/799-net-zx279133-ppu-lab-debugfs.patch.user-slot-disabled
lab_patch_disabled=0
wrapper_dir=
cmdline_config=target/linux/zte/zx279133/config-7.3
cmdline_backup=$(mktemp)
cmdline_changed=0
cp "$cmdline_config" "$cmdline_backup"
if [[ -n ${SG350H_PPU_USER_CMDLINE:-} ]]; then
  sed -i "s|^CONFIG_CMDLINE=.*|CONFIG_CMDLINE=\"$SG350H_PPU_USER_CMDLINE\"|" "$cmdline_config"
  cmdline_changed=1
fi
if [[ -f "$lab_patch" ]]; then
  mv "$lab_patch" "$lab_patch_disabled_path"
  lab_patch_disabled=1
fi
cleanup() {
  if (( lab_patch_disabled )); then
    mv "$lab_patch_disabled_path" "$lab_patch"
  fi
  if (( cmdline_changed )); then
    cp "$cmdline_backup" "$cmdline_config"
  fi
  rm -f "$cmdline_backup"
  if [[ -n "$wrapper_dir" ]]; then
    rm -rf "$wrapper_dir"
  fi
}
trap cleanup EXIT
patch_target=target/linux/zte/patches-7.3/799-net-zx279133-ppu-user-slot.patch
patch_changed=0
if ! cmp -s "$user_patch" "$patch_target"; then
  cp "$user_patch" "$patch_target"
  patch_changed=1
fi
patch_sha=$(sha256sum "$user_patch" | cut -d' ' -f1)

./scripts/feeds update -a
./scripts/feeds install -a
cp "$repo_dir/lab.config" .config
mkdir -p files/etc/init.d files/etc/modules.d files/lib/firmware
cp "$repo_dir/ppu-user.init" files/etc/init.d/ppu-user
chmod 0755 files/etc/init.d/ppu-user
if [[ ${SG350H_PPU_USER_DISABLE:-0} == 1 ]]; then
  printf '%s\n' 'npu vlan_offload=1 ppu_user_disable=1' > files/etc/modules.d/30-zte-npu
else
  rm -f files/etc/modules.d/30-zte-npu
fi
if [[ -n "$user_program" ]]; then
  cp "$user_program" files/lib/firmware/zx279133-ppu-user.bin
else
  rm -f files/lib/firmware/zx279133-ppu-user.bin
fi
program_sha=none
if [[ -f files/lib/firmware/zx279133-ppu-user.bin ]]; then
  program_sha=$(sha256sum files/lib/firmware/zx279133-ppu-user.bin | cut -d' ' -f1)
fi
printf 'SG350H PPU user slot\nZWRT commit %s\n%s sha256 %s\nprogram sha256 %s\ndisable %s\n' \
  "$source_ref" "$(basename "$user_patch")" "$patch_sha" "$program_sha" \
  "${SG350H_PPU_USER_DISABLE:-0}" > files/etc/sg350h-ppu-user-build

make defconfig
grep -Fxq 'CONFIG_TARGET_zte_zx279133_DEVICE_star_sg350h=y' .config
grep -Fxq 'CONFIG_TARGET_ROOTFS_INITRAMFS=y' .config
if grep -Fxq 'CONFIG_KERNEL_MTD_PARTITIONED_MASTER=y' .config; then
  printf 'The PPU user-slot image must hide the writable whole-chip MTD master.\n' >&2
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
if (( cmdline_changed )); then
  clean_kernel=1
fi
if [[ -n "$kernel_source" ]] &&
   ! grep -Fq 'PPU user slot active' "$kernel_source/drivers/net/ethernet/zte/zx279133-np.c"; then
  clean_kernel=1
fi

build_stamp=$(mktemp)
jobs=${SG350H_BUILD_JOBS:-8}
wrapper_dir=$(mktemp -d)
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
    */799-net-zx279133-ppu-user-slot.patch)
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
  rm -rf build_dir/target-*/linux-zte_zx279133/linux-[0-9]*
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
   ! grep -Fq 'PPU user slot active' "$kernel_source/drivers/net/ethernet/zte/zx279133-np.c"; then
  printf 'The prepared kernel does not match the selected PPU user-slot patch.\n' >&2
  exit 1
fi

output=$(ls -t "$(pwd)"/bin/targets/zte/zx279133/*star_sg350h-initramfs.itb 2>/dev/null | head -1)
if [[ -z "$output" || ! "$output" -nt "$build_stamp" || ! -f "$output" ]]; then
  printf 'PPU user-slot image was not produced by this build.\n' >&2
  exit 1
fi
printf 'PPU user-slot image: %s\n' "$output"
printf 'Baked program sha256: %s\n' "$program_sha"
