#!/usr/bin/env bash
# Build the standalone backing test and both combined IOU/MMU bus variants.
set -euo pipefail

tests_dir="$(cd "$(dirname "$0")" && pwd)"
repo_dir="$(cd "$tests_dir/../../.." && pwd)"
build_dir="$(mktemp -d)"
original_image="$repo_dir/images/harddrive/hdd_01.bin"
original_hash="$(sha256sum -- "$original_image" | awk '{print $1}')"
echo "Original HDD image SHA-256 before tests: $original_hash"

cleanup() {
    local status=$?
    local final_hash
    final_hash="$(sha256sum -- "$original_image" | awk '{print $1}')"
    echo "Original HDD image SHA-256 after tests:  $final_hash"
    if [[ "$final_hash" != "$original_hash" ]]; then
        echo "FAIL: original HDD image changed during verification" >&2
        status=1
    fi
    if [[ -n "$(git -C "$repo_dir" status --porcelain -- images/harddrive/hdd_01.bin)" ]]; then
        echo "FAIL: original HDD image has a Git worktree or index change" >&2
        status=1
    fi
    rm -rf -- "$build_dir"
    exit "$status"
}
trap cleanup EXIT

CC="${CC:-cc}"
export VERILATOR_ROOT="${VERILATOR_ROOT:-$HOME/Tools/verilator}"
verilator="$VERILATOR_ROOT/bin/verilator"

onboard="$repo_dir/emulator/onboard"
cpld="$repo_dir/cpld"
headers=("-I$onboard" "-I$cpld" "-I$repo_dir/system"
         "-I$repo_dir/source" "-I$repo_dir/framework"
         "-I$repo_dir/emulator/rtl_video_ctrl" "-I$repo_dir/emulator/slot_peripherals")

verify_image() {
    local image="$1"

    # Slot 0 starts with zero bytes. The entire upper bank must stay blank.
    if [[ $(wc -c < "$image") -ne 131072 ]] ||
       ! cmp -s -n 4 "$image" /dev/zero ||
       ! cmp -s -i 65536:0 -n 65536 "$image" /dev/zero; then
        echo "FAIL: wrong image size, first bytes, or reserved bank in $image" >&2
        exit 1
    fi
    sha256sum "$image"
}

"$CC" -std=c11 -Wall -Wextra -Werror -O2 -I"$onboard" \
    "$tests_dir/test_rom_backing.c" "$onboard/rom_backing.c" -o "$build_dir/test_rom_backing"
mkdir "$build_dir/blocked"
"$build_dir/test_rom_backing" "$build_dir/backing.bin" "$build_dir/blocked"
verify_image "$build_dir/backing.bin"
test -d "$build_dir/blocked"
if compgen -G "$build_dir/*.tmp.*" > /dev/null; then
    echo "FAIL: export left a temporary file" >&2
    exit 1
fi

test_cflags=(-std=c11 -Wall -Wextra -Werror -O2 -DFILESYS_DRV_TEST -DIOMEM_TIMEOUT_SERVICE_CYCLES=2000
             "${headers[@]}")
"$CC" "${test_cflags[@]}" -c "$onboard/iomem_controller.c" -o "$build_dir/iomem_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/spi_controller.c" -o "$build_dir/spi_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/harddrive_controller.c" -o "$build_dir/harddrive_controller.o"
"$CC" "${test_cflags[@]}" -c "$repo_dir/source/filesys_drv.c" -o "$build_dir/filesys_drv.o"
"$CC" -std=c11 -Wall -Wextra -Werror -O2 "${headers[@]}" \
    -c "$onboard/memory_controller.c" -o "$build_dir/memory_controller.o"
"$CC" -std=c11 -Wall -Wextra -Werror -O2 -I"$onboard" \
    -c "$onboard/rom_backing.c" -o "$build_dir/rom_backing.o"

run_bus_test() {
    local tag="$1"
    shift
    local objdir="$build_dir/$tag"
    local fixture_root="$build_dir/hdd-images-$tag"
    mkdir -p "$fixture_root/harddrive"
    cp --reflink=auto -- "$original_image" "$fixture_root/harddrive/hdd_01.bin"

    "$verilator" --cc --exe --build -j 2 -Wall --pins-inout-enables \
        -D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY -DSPK_IN_MMU "$@" \
        --top-module IOU_MMU_tb --Mdir "$objdir" \
        "-I$repo_dir/rtl_IOU" "-I$repo_dir/rtl_MMU" \
        -CFLAGS "${headers[*]} -DIOU_MMU_TEST -DFILESYS_DRV_TEST $*" \
        -LDFLAGS "$build_dir/memory_controller.o $build_dir/rom_backing.o $build_dir/iomem_controller.o $build_dir/spi_controller.o $build_dir/harddrive_controller.o $build_dir/filesys_drv.o" \
        "$repo_dir/rtl_IOU_MMU_TB/IOU_MMU_tb.v" "$tests_dir/test_rom_bus.cpp" "$tests_dir/test_iomem_hdd.cpp" \
        "$cpld/rtl_model.cpp" "$cpld/rtl_interface.cpp" "$cpld/rtl_cpu_bus.cpp" \
        "$cpld/rtl_memory_bus.cpp" "$cpld/rtl_interconnect.cpp" "$cpld/rtl_spi_slave.cpp"

    printf 'Combined ROM bus (%s)\n' "$tag"
    "$objdir/VIOU_MMU_tb" "$build_dir/bus-$tag.bin" "$fixture_root"
    verify_image "$build_dir/bus-$tag.bin"
}

run_bus_test default
run_bus_test full -DFULL_MMU_ADDR
cmp "$build_dir/bus-default.bin" "$build_dir/bus-full.bin"
