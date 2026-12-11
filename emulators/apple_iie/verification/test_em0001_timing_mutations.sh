#!/usr/bin/env bash
set -Eeuo pipefail
ulimit -c 0

repo_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
evidence_dir=${EM0001_MUTATION_EVIDENCE_DIR:-"$repo_dir/docs/verification/CPLD-EM-0001/mutations"}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$evidence_dir"

verilator_root=${VERILATOR_ROOT:-$HOME/Tools/verilator}
verilator=$verilator_root/bin/verilator
cc=${CC:-cc}
if [[ ! -x "$verilator" ]]; then
    verilator=$(command -v verilator || true)
fi
if [[ -z "$verilator" || ! -x "$verilator" ]]; then
    echo "Cannot locate Verilator (VERILATOR_ROOT=${VERILATOR_ROOT:-unset})" >&2
    exit 2
fi

summary="$evidence_dir/results.txt"
: > "$summary"
trace_path=${EM0001_TIMING_TRACE:-"$repo_dir/docs/verification/CPLD-EM-0001/traces/cpu-bus-timing.csv"}

build_probe() {
    local name=$1 rtl_dir="$tmp/$1/rtl" obj_dir="$tmp/$1/obj"
    mkdir -p "$rtl_dir" "$obj_dir" "$tmp/$name/cpp"
    cp -- "$repo_dir/rtl/apple_fpga/rtl_single/"*.v "$rtl_dir/"
    cp -- "$repo_dir/emulators/apple_iie/cpld/rtl_model.cpp" "$repo_dir/emulators/apple_iie/cpld/rtl_interface.cpp" \
        "$repo_dir/emulators/apple_iie/cpld/rtl_cpu_bus.cpp" "$repo_dir/emulators/apple_iie/cpld/rtl_memory_bus.cpp" \
        "$repo_dir/emulators/apple_iie/cpld/rtl_interconnect.cpp" "$repo_dir/emulators/apple_iie/cpld/rtl_spi_slave.cpp" \
        "$tmp/$name/cpp/"

    if [[ "$name" == cached_read_at_phi2_fall ]]; then
        python3 - "$tmp/$name/cpp/rtl_memory_bus.cpp" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
old_fall = """    if( phi2_fell )
    {
        mmu->last_phi2_fall_edge = mmu->master_half_edge_counter;

        if( !mmu->cpu_rw )
"""
new_fall = """    if( phi2_fell )
    {
        mmu->last_phi2_fall_edge = mmu->master_half_edge_counter;
        if( mmu->cpu_rw )
            cpu_bus_capture( context ); // deliberate early-snapshot mutation

        if( !mmu->cpu_rw )
"""
if text.count(old_fall) != 1:
    raise SystemExit("cached_read_at_phi2_fall: expected one PHI2 falling-edge target")
text = text.replace(old_fall, new_fall)
old_sample = """        cpu_bus_capture( context );
        mmu->cpu_bus_valid = TRUE;
"""
if text.count(old_sample) != 1:
    raise SystemExit("cached_read_at_phi2_fall: expected one post-PHI2 sample target")
text = text.replace(old_sample,
                    "        if( !mmu->cpu_rw )\n"
                    "            cpu_bus_capture( context );\n"
                    "        mmu->cpu_bus_valid = TRUE;\n")
path.write_text(text)
PY
    elif [[ "$name" == physical_data_contention_before_write_commit ]]; then
        python3 - "$rtl_dir/cpld_top.v" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
old = "wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PH3;"
new = "wire cpld_data_drive = (~DATA_EN_N & CPU_RW & RESET & DMA_N & PH3) | ~BUS_WR_N;"
if text.count(old) != 1:
    raise SystemExit("physical DATA contention mutation: expected one CPLD output gate")
path.write_text(text.replace(old, new))
PY
    fi

    local c_includes="-I$repo_dir/emulators/apple_iie/cpld -I$repo_dir/host_common/system -I$repo_dir/host_common/framework -I$repo_dir/emulators/apple_iie/emulator/onboard -I$repo_dir/emulators/apple_iie/emulator/rtl_cpu_65816 -I$repo_dir/emulators/apple_iie/emulator/rtl_video_ctrl -I$repo_dir/emulators/apple_iie/emulator/slot_peripherals"
    "$cc" -std=c11 -O2 -ffunction-sections -fdata-sections $c_includes \
        -c "$repo_dir/emulators/apple_iie/emulator/onboard/board_service.c" \
        -o "$tmp/$name/board_service.o"
    "$cc" -std=c11 -O2 -ffunction-sections -fdata-sections $c_includes \
        -c "$repo_dir/emulators/apple_iie/emulator/onboard/memory_controller.c" \
        -o "$tmp/$name/memory_controller.o"

    local includes="-I$repo_dir/emulators/apple_iie/cpld -I$repo_dir/host_common/system -I$repo_dir/host_common/framework -I$repo_dir/emulators/apple_iie/emulator/onboard -I$repo_dir/emulators/apple_iie/emulator/rtl_cpu_65816 -I$repo_dir/emulators/apple_iie/emulator/rtl_video_ctrl -I$repo_dir/emulators/apple_iie/emulator/slot_peripherals -I$repo_dir/rtl/build/apple_fpga/rtl_single/obj_dir -I$verilator_root/include -I$verilator_root/include/vltstd"
    "$verilator" --cc --exe --build -j 2 -Wno-UNUSEDPARAM --pins-inout-enables \
        --top-module cpld_top --Mdir "$obj_dir" -I"$rtl_dir" \
        -CFLAGS "$includes -std=c++17 -ffunction-sections -fdata-sections" \
        -LDFLAGS "$tmp/$name/board_service.o $tmp/$name/memory_controller.o -Wl,--gc-sections" \
        "$rtl_dir"/*.v \
        "$repo_dir/emulators/apple_iie/emulator/onboard/verification/test_em0001_timing.cpp" \
        "$repo_dir/emulators/apple_iie/verification/em0001_timing_probe_main.cpp" \
        "$tmp/$name/cpp/rtl_model.cpp" "$tmp/$name/cpp/rtl_interface.cpp" \
        "$tmp/$name/cpp/rtl_cpu_bus.cpp" "$tmp/$name/cpp/rtl_memory_bus.cpp" \
        "$tmp/$name/cpp/rtl_interconnect.cpp" "$tmp/$name/cpp/rtl_spi_slave.cpp" \
        > "$evidence_dir/$name-build.log" 2>&1 || {
            cat "$evidence_dir/$name-build.log" >&2
            echo "$name: Verilator build failed" >&2
            return 1
        }
}

build_probe clean
if ! "$tmp/clean/obj/Vcpld_top" "$trace_path" > "$evidence_dir/clean-probe.log" 2>&1; then
    cat "$evidence_dir/clean-probe.log"
    echo "FAIL: unmodified EM-0001 scheduler failed its directed timing probe" >&2
    exit 1
fi
cat "$evidence_dir/clean-probe.log"
echo "PASS clean scheduler" | tee -a "$summary"

build_probe cached_read_at_phi2_fall
set +e
"$tmp/cached_read_at_phi2_fall/obj/Vcpld_top" \
    > "$evidence_dir/cached_read_at_phi2_fall-probe.log" 2>&1
status=$?
set -e
if [[ $status -eq 0 ]] || \
   ! rg -Fq -- "FAIL: EM-0001 read resolves current physical DATA drivers at the post-PHI2 sample" \
       "$evidence_dir/cached_read_at_phi2_fall-probe.log"; then
    cat "$evidence_dir/cached_read_at_phi2_fall-probe.log"
    echo "FAIL: cached-read mutation did not fail for the post-PHI2 sample assertion" >&2
    exit 1
fi
cat "$evidence_dir/cached_read_at_phi2_fall-probe.log"
printf 'PASS cached_read_at_phi2_fall (exit %s; failed at post-PHI2 physical sample assertion)\n' \
    "$status" | tee -a "$summary"

build_probe physical_data_contention_before_write_commit
set +e
"$tmp/physical_data_contention_before_write_commit/obj/Vcpld_top" \
    > "$evidence_dir/physical_data_contention_before_write_commit-probe.log" 2>&1
status=$?
set -e
if [[ $status -eq 0 ]] || \
   ! rg -Fq -- "Invalid CPU SRAM write (physical DATA contention during SRAM write)" \
       "$evidence_dir/physical_data_contention_before_write_commit-probe.log" || \
   ! rg -Fq -- "SRAM_BEFORE_MUTATION valid=1 value=\$A0" \
       "$evidence_dir/physical_data_contention_before_write_commit-probe.log"; then
    cat "$evidence_dir/physical_data_contention_before_write_commit-probe.log"
    echo "FAIL: write contention was not rejected before the SRAM sentinel changed" >&2
    exit 1
fi
cat "$evidence_dir/physical_data_contention_before_write_commit-probe.log"
printf 'PASS physical_data_contention_before_write_commit (exit %s; rejected before SRAM mutation, sentinel remained $A0)\n' \
    "$status" | tee -a "$summary"

echo "EM-0001: early-read and pre-commit physical-contention mutations detected" | tee -a "$summary"
