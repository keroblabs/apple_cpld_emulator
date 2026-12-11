#!/usr/bin/env bash
# Build backing and integration tests against the consolidated default cpld_top.
set -euo pipefail

tests_dir="$(cd "$(dirname "$0")" && pwd)"
repo_dir="$(cd "$tests_dir/../../../../.." && pwd)"
cd "$repo_dir/emulators/apple_iie"
build_dir="$(mktemp -d)"
original_image="$repo_dir/emulators/apple_iie/images/harddrive/hdd_01.bin"
original_hash="$(sha256sum -- "$original_image" | awk '{print $1}')"
echo "Original HDD image SHA-256 before tests: $original_hash"
original_disk="$repo_dir/emulators/apple_iie/images/discs/solo-flight.dsk"
disk_hash=""
disk_root=-

cleanup() {
    local status=$?
    local final_hash
    final_hash="$(sha256sum -- "$original_image" | awk '{print $1}')"
    echo "Original HDD image SHA-256 after tests:  $final_hash"
    if [[ "$final_hash" != "$original_hash" ]]; then
        echo "FAIL: original HDD image changed during verification" >&2
        status=1
    fi
    if [[ -n "$(git -C "$repo_dir" status --porcelain -- emulators/apple_iie/images/harddrive/hdd_01.bin)" ]]; then
        echo "FAIL: original HDD image has a Git worktree or index change" >&2
        status=1
    fi
    if [[ -n "$disk_hash" ]]; then
        local final_disk_hash
        final_disk_hash="$(sha256sum -- "$original_disk" | awk '{print $1}')"
        echo "Original Disk II image SHA-256 after tests:  $final_disk_hash"
        if [[ "$final_disk_hash" != "$disk_hash" ]]; then
            echo "FAIL: original Disk II image changed during verification" >&2
            status=1
        fi
    fi
    rm -rf -- "$build_dir"
    exit "$status"
}
trap cleanup EXIT

CC="${CC:-cc}"
export VERILATOR_ROOT="${VERILATOR_ROOT:-$HOME/Tools/verilator}"
verilator="$VERILATOR_ROOT/bin/verilator"

# Oscillator-domain peripherals use the same real /14 divider as the system
# integration. Run their directed asynchronous-clock and timing checks first.
if [[ "${EM0001_PRODUCTION_PROBE_ONLY:-0}" != 1 ]]; then
    bash "$repo_dir/rtl/apple_fpga/verification/test_clock_block.sh"
    bash "$repo_dir/rtl/apple_fpga/verification/test_mailbox_cdc.sh"
    bash "$repo_dir/rtl/apple_fpga/verification/test_paddle_block.sh"
fi

onboard="$repo_dir/emulators/apple_iie/emulator/onboard"
cpld="$repo_dir/emulators/apple_iie/cpld"
rtl_single="${CPLD_RTL_DIR:-$repo_dir/rtl/apple_fpga/rtl_single}"
rtl_files=("$rtl_single"/*.v)
headers=("-I$onboard" "-I$cpld" "-I$repo_dir/host_common/system"
         "-I$repo_dir/emulators/apple_iie/source" "-I$repo_dir/host_common/framework"
         "-I$repo_dir/emulators/apple_iie/emulator/rtl_video_ctrl" "-I$repo_dir/emulators/apple_iie/emulator/slot_peripherals"
         "-I$repo_dir/emulators/apple_iie/emulator/rtl_cpu_65816" "-I$repo_dir/emulators/apple_iie/emulator/disasm_65816"
         "-I$repo_dir/emulators/apple_iie/xa_embedded")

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

test_cflags=(-std=c11 -Wall -Wextra -Werror -O2 -DFILESYS_DRV_TEST -DIOMEM_CONTROLLER_TEST -DIOMEM_TIMEOUT_SERVICE_CYCLES=2000
             "${headers[@]}")
"$CC" "${test_cflags[@]}" -c "$onboard/iomem_controller.c" -o "$build_dir/iomem_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/spi_controller.c" -o "$build_dir/spi_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/harddrive_controller.c" -o "$build_dir/harddrive_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/boot_stage1_stream.c" -o "$build_dir/boot_stage1_stream.o"
"$CC" "${test_cflags[@]}" -c "$onboard/boot_stage1_controller.c" -o "$build_dir/boot_stage1_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/rom_download_stream.c" -o "$build_dir/rom_download_stream.o"
"$CC" "${test_cflags[@]}" -c "$onboard/rom_download_controller.c" -o "$build_dir/rom_download_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/keyboard_controller.c" -o "$build_dir/keyboard_controller.o"
"$CC" "${test_cflags[@]}" -c "$onboard/board_service.c" -o "$build_dir/board_service.o"
"$CC" "${test_cflags[@]}" -c "$onboard/onboard_transport.c" -o "$build_dir/onboard_transport.o"
"$CC" "${test_cflags[@]}" -c "$repo_dir/emulators/apple_iie/source/filesys_drv.c" -o "$build_dir/filesys_drv.o"
"$CC" -std=c11 -Wall -Wextra -Werror -O2 "${headers[@]}" \
    -c "$onboard/memory_controller.c" -o "$build_dir/memory_controller.o"
"$CC" -std=c11 -O2 "${headers[@]}" \
    -c "$repo_dir/emulators/apple_iie/emulator/rtl_video_ctrl/mmu_controller.c" -o "$build_dir/mmu_controller.o"
"$CC" -std=c11 -O2 "${headers[@]}" \
    -c "$repo_dir/emulators/apple_iie/emulator/rtl_video_ctrl/sw_switch.c" -o "$build_dir/sw_switch.o"
"$CC" -std=c11 -Wall -Wextra -Werror -O2 -I"$onboard" \
    -c "$onboard/rom_backing.c" -o "$build_dir/rom_backing.o"
"$CC" "${test_cflags[@]}" -c "$onboard/rom_firmware.c" -o "$build_dir/rom_firmware.o"
"$CC" -std=c11 -O2 "${headers[@]}" \
    -c "$repo_dir/emulators/apple_iie/emulator/slot_peripherals/disc_drive.c" -o "$build_dir/disc_drive.o"
"$CC" -std=c11 -O2 "${headers[@]}" \
    -c "$repo_dir/emulators/apple_iie/emulator/rtl_cpu_65816/rtl_cpu_65816.c" -o "$build_dir/rtl_cpu_65816.o"
"$CC" -std=c11 -O2 "${headers[@]}" \
    -c "$repo_dir/emulators/apple_iie/emulator/disasm_65816/disasm_816.c" -o "$build_dir/disasm_816.o"
xa_objects=()
for xa_source in "$repo_dir"/emulators/apple_iie/xa_embedded/*.c; do
    xa_object="$build_dir/xa_$(basename "${xa_source%.c}").o"
    "$CC" -std=c11 -O2 -DFILESYS_DRV_TEST "${headers[@]}" \
        -c "$xa_source" -o "$xa_object"
    xa_objects+=("$xa_object")
done

fixture_root="$build_dir/hdd-images"
mkdir -p "$fixture_root/harddrive"
cp --reflink=auto -- "$original_image" "$fixture_root/harddrive/hdd_01.bin"
if [[ -r "$original_disk" ]]; then
    disk_hash="$(sha256sum -- "$original_disk" | awk '{print $1}')"
    echo "Original Disk II image SHA-256 before tests: $disk_hash"
    disk_root="$build_dir/disk-ii"
    mkdir -p "$disk_root/discs"
    cp --reflink=auto -- "$original_disk" "$disk_root/discs/solo-flight.dsk"
fi

"$verilator" --cc --exe --build -j 2 -Wall -Wno-UNUSEDPARAM --pins-inout-enables \
    -D_DEBUG_GPIO -DEXTERNAL_CPU -DEXTERNAL_MEMORY \
    --top-module cpld_top --Mdir "$build_dir/cpld_top" "-I$rtl_single" \
    -CFLAGS "${headers[*]} -DFILESYS_DRV_TEST -DIOMEM_CONTROLLER_TEST -DIOMEM_TIMEOUT_SERVICE_CYCLES=2000" \
    -LDFLAGS "$build_dir/memory_controller.o $build_dir/mmu_controller.o $build_dir/sw_switch.o $build_dir/rom_backing.o $build_dir/rom_firmware.o $build_dir/boot_stage1_stream.o $build_dir/boot_stage1_controller.o $build_dir/rom_download_stream.o $build_dir/rom_download_controller.o $build_dir/iomem_controller.o $build_dir/spi_controller.o $build_dir/harddrive_controller.o $build_dir/keyboard_controller.o $build_dir/board_service.o $build_dir/onboard_transport.o $build_dir/filesys_drv.o $build_dir/disc_drive.o $build_dir/rtl_cpu_65816.o $build_dir/disasm_816.o ${xa_objects[*]}" \
    "${rtl_files[@]}" "$tests_dir/test_input_driver.cpp" "$tests_dir/test_rom_bus.cpp" \
    "$tests_dir/test_external_peripherals.cpp" \
    "$tests_dir/test_peripheral_pins.cpp" "$tests_dir/test_iomem_hdd.cpp" "$tests_dir/test_slot7_firmware.cpp" \
    "$tests_dir/test_boot_storage.cpp" "$tests_dir/test_rom_download.cpp" \
    "$tests_dir/test_boot_stage1.cpp" \
    "$tests_dir/test_rom_bootloader.cpp" \
    "$tests_dir/test_em0001_timing.cpp" \
    "$tests_dir/test_em0001_production_completion.cpp" \
    "$cpld/rtl_model.cpp" "$cpld/rtl_interface.cpp" "$cpld/rtl_cpu_bus.cpp" \
    "$cpld/rtl_memory_bus.cpp" "$cpld/rtl_interconnect.cpp" "$cpld/rtl_spi_slave.cpp"

if [[ "${EM0001_PRODUCTION_PROBE_ONLY:-0}" == 1 ]]; then
    "$build_dir/cpld_top/Vcpld_top" --em0001-production-probe \
        "${EM0001_PROBE_TARGET:-both}"
    exit $?
fi

if [[ "${ROM_BUS_ONLY:-0}" == 1 ]]; then
    "$build_dir/cpld_top/Vcpld_top" "$build_dir/bus-default.bin" || exit $?
    verify_image "$build_dir/bus-default.bin"
    exit 0
fi

if [[ "${LEGACY_DESKTOP_ONLY:-0}" == 1 ]]; then
    "$build_dir/cpld_top/Vcpld_top" --desktop-cpu basic
    exit 0
fi

"$build_dir/cpld_top/Vcpld_top" --rom-download-stream "$fixture_root" || exit $?
"$build_dir/cpld_top/Vcpld_top" --rom-download "$fixture_root" || exit $?
"$build_dir/cpld_top/Vcpld_top" --boot-stage1 "$repo_dir/emulators/apple_iie/firmware/bootloader/boot_stage1.hex" || exit $?
"$build_dir/cpld_top/Vcpld_top" --boot-rom-registers "$repo_dir/emulators/apple_iie/firmware/bootloader/boot_stage0.hex" || exit $?
ROM_BOOT_MODE=integrated "$build_dir/cpld_top/Vcpld_top" --production-rom-boot "$repo_dir/emulators/apple_iie/images" || exit $?
ROM_BOOT_MODE=desktop "$build_dir/cpld_top/Vcpld_top" --production-rom-boot "$repo_dir/emulators/apple_iie/images" || exit $?
HW0016_TIMING_TRACE="$repo_dir/docs/verification/CPLD-HW-0016/traces/cpu-bus-timing.csv" \
    "$build_dir/cpld_top/Vcpld_top" --hw0016-timing || exit $?
CPLD_EM0001_TIMING_TRACE="$repo_dir/docs/verification/CPLD-EM-0001/traces/cpu-bus-timing.csv" \
    "$build_dir/cpld_top/Vcpld_top" --em0001-timing || exit $?
if [[ "${ROM_BOOT_TEST_ONLY:-0}" == 1 ]]; then
    exit 0
fi

printf 'Consolidated single-interface cpld_top integration (MEM_ADDR_OUT A18..A8)\n'
status=0
"$build_dir/cpld_top/Vcpld_top" "$build_dir/bus-default.bin" || status=1
"$build_dir/cpld_top/Vcpld_top" --integrated-cpu "$fixture_root" "$original_image" || status=1
"$build_dir/cpld_top/Vcpld_top" --desktop-cpu basic || status=1
"$build_dir/cpld_top/Vcpld_top" --desktop-cpu card || status=1
if [[ "$disk_root" == - ]]; then
    echo "Desktop Disk II bootstrap/read NOT TESTED (no local disk image)"
else
    "$build_dir/cpld_top/Vcpld_top" --desktop-cpu "$disk_root" || status=1
fi
verify_image "$build_dir/bus-default.bin"
bash "$repo_dir/rtl/apple_fpga/verification/test_hw0009_data_bus_mutation.sh"
bash "$repo_dir/rtl/apple_fpga/verification/test_hw0010_bank7_mutation.sh"
bash "$repo_dir/rtl/apple_fpga/verification/test_hw0016_timing_mutations.sh"
bash "$repo_dir/emulators/apple_iie/verification/test_em0001_timing_mutations.sh"
bash "$repo_dir/emulators/apple_iie/verification/test_em0001_production_mutations.sh"
exit "$status"
