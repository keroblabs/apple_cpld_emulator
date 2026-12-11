#!/usr/bin/env bash
set -Eeuo pipefail

repo_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
evidence_dir=${HW0016_MUTATION_EVIDENCE_DIR:-"$repo_dir/docs/verification/CPLD-HW-0016/mutations"}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$evidence_dir"

verilator=${VERILATOR_ROOT:-$HOME/Tools/verilator}/bin/verilator
if [[ ! -x "$verilator" ]]; then
    verilator=$(command -v verilator || true)
fi
if [[ -z "$verilator" || ! -x "$verilator" ]]; then
    echo "Cannot locate Verilator (VERILATOR_ROOT=${VERILATOR_ROOT:-unset})" >&2
    exit 2
fi

probe="$repo_dir/rtl/apple_fpga/verification/hw0016_timing_probe.cpp"
summary="$evidence_dir/results.txt"
: > "$summary"

build_probe() {
    local name=$1 rtl_dir="$tmp/$1/rtl" obj_dir="$tmp/$1/obj"
    mkdir -p "$rtl_dir" "$obj_dir"
    cp -- "$repo_dir/rtl/apple_fpga/rtl_single/"*.v "$rtl_dir/"
    if [[ "$name" != clean ]]; then
        python3 - "$rtl_dir" "$name" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])
name = sys.argv[2]

def replace_once(file, old, new):
    path = root / file
    text = path.read_text()
    if text.count(old) != 1:
        raise SystemExit(f"{name}: expected one mutation target in {file}")
    path.write_text(text.replace(old, new))

if name == "sram_read_uses_phi2":
    replace_once("mmu_addr.v", "wire        read_phase_valid    = RESET & DMA_N & PH3;",
                "wire        read_phase_valid    = RESET & DMA_N & PHI_0;")
elif name == "cpld_oe_uses_phi2":
    replace_once("cpld_top.v", "wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PH3;",
                "wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PHI_0;")
elif name == "stage0_read_hold_lost":
    replace_once("cpld_top.v", "assign DATA_EN_N = dbus_en & ~boot_select;",
                "assign DATA_EN_N = dbus_en & ~(boot_exit_select | (boot_rom_select & PHI_0));")
elif name == "iomem_capture_at_plus1t":
    replace_once("iomem_block.v", "        if (phi0_rise_d) begin",
                "        if (phi0_rise) begin")
elif name == "sram_we_extends_into_ph3":
    replace_once("mmu_addr.v", "wire        write_phase_valid   = RESET & DMA_N & PHI_0;",
                "wire        write_phase_valid   = RESET & DMA_N & PH3;")
elif name == "cfff_retires_at_phi2_fall":
    replace_once("slot_control.v", """always @(posedge CLK_14M) begin
    phi0_sampled <= PHI_0;
    if (~RESET) begin
        slot_index_r <= 3'd0;
        cfff_release_pending <= 1'b0;
    end else if (!DMA_N) begin
        cfff_release_pending <= 1'b0;
    end else begin
        if (phi0_rise) begin
            if (IOSEL_INT) begin
                slot_index_r <= ADDR_10_8;
                cfff_release_pending <= 1'b0;
            end else if (CFFF_INT) begin
                cfff_release_pending <= 1'b1;
            end
        end

        // At this master edge PHI2 is low while PH3 is still high; the
        // read sample has passed and read ownership is about to end.
        if (!PHI_0 && PH3 && cfff_release_pending) begin
            slot_index_r <= 3'd0;
            cfff_release_pending <= 1'b0;
        end
    end
end""", """always @(negedge PHI_0) begin
    if (~RESET) begin
        slot_index_r <= 3'd0;
        cfff_release_pending <= 1'b0;
    end else if (DMA_N) begin
        if (IOSEL_INT) begin
            slot_index_r <= ADDR_10_8;
            cfff_release_pending <= 1'b0;
        end else if (CFFF_INT) begin
            slot_index_r <= 3'd0;
            cfff_release_pending <= 1'b0;
        end
    end
end""")
elif name == "iomem_read_effect_early":
    replace_once("spi_iface.v", """            reg_rd_pending_clr_latched <= ~reg_rd_pending_clr &&
                                          reg_rd_pending_state;
            reg_kbd_pending_clr_latched <= ~reg_kbd_pending_clr &&
                                           reg_kbd_pending_state;""", """            reg_rd_pending_clr_latched <= ~reg_rd_pending_clr &&
                                          reg_rd_pending_state;
            if (~reg_rd_pending_clr && reg_rd_pending_state)
                reg_rd_data_int <= 8'h00;
            reg_kbd_pending_clr_latched <= ~reg_kbd_pending_clr &&
                                           reg_kbd_pending_state;""")
else:
    raise SystemExit(f"unknown mutation: {name}")
PY
    fi

    "$verilator" --cc --exe --build -j 2 -Wno-UNUSEDPARAM --pins-inout-enables \
        --top-module cpld_top --Mdir "$obj_dir" -I"$rtl_dir" \
        "$rtl_dir"/*.v "$probe" \
        > "$evidence_dir/$name-build.log" 2>&1 || {
            cat "$evidence_dir/$name-build.log" >&2
            echo "$name: Verilator build failed" >&2
            return 1
        }
}

run_clean() {
    build_probe clean
    "$tmp/clean/obj/Vcpld_top" > "$evidence_dir/clean-probe.log" 2>&1 || {
        cat "$evidence_dir/clean-probe.log"
        echo "FAIL: unmodified RTL failed the HW-0016 timing probe" >&2
        return 1
    }
    cat "$evidence_dir/clean-probe.log"
    echo "PASS clean RTL" | tee -a "$summary"
}

run_mutation() {
    local name=$1 expected=$2 status
    build_probe "$name"
    set +e
    "$tmp/$name/obj/Vcpld_top" > "$evidence_dir/$name-probe.log" 2>&1
    status=$?
    set -e
    if [[ $status -eq 0 ]] || ! rg -Fq -- "$expected" "$evidence_dir/$name-probe.log"; then
        cat "$evidence_dir/$name-probe.log"
        echo "FAIL: $name did not fail for its targeted timing assertion" >&2
        return 1
    fi
    printf 'PASS %s (exit %s; matched: %s)\n' "$name" "$status" "$expected" \
        | tee -a "$summary"
}

run_clean
run_mutation sram_read_uses_phi2 \
    "FAIL: SRAM read enable waits until the delayed PH3 rising edge"
run_mutation cpld_oe_uses_phi2 \
    "FAIL: logical read selection does not drive DATA before PH3"
run_mutation stage0_read_hold_lost \
    "FAIL: CPLD read data remains enabled through the PH3 tail"
run_mutation iomem_capture_at_plus1t \
    "FAIL: IOMEM does not capture the poison byte at +T"
run_mutation sram_we_extends_into_ph3 \
    "FAIL: SRAM WE terminates at PHI2_O fall and never extends into PH3"
run_mutation cfff_retires_at_phi2_fall \
    "FAIL: CFFF retains read ownership after PHI2_O falls until the sample boundary"
run_mutation iomem_read_effect_early \
    "FAIL: IOMEM read side effect preserves the pending byte through PH3 sample"

echo "HW-0016: 7 targeted timing mutations detected" | tee -a "$summary"
