#!/usr/bin/env bash
set -Eeuo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trace_output="${TRACE_OUTPUT:-}"
if command -v iverilog >/dev/null && command -v vvp >/dev/null; then
    iverilog -g2012 -s clock_block_tb -o "$tmp/clock_tb" \
        "$root/rtl/apple_fpga/rtl_single/clock_block.v" "$root/rtl/apple_fpga/verification/clock_block_tb.v"
    if [[ -n "$trace_output" ]]; then
        (cd "$tmp" && vvp ./clock_tb +dump)
    else
        (cd "$tmp" && vvp ./clock_tb)
    fi
elif command -v verilator >/dev/null; then
    trace_args=()
    if [[ -n "$trace_output" ]]; then
        trace_args+=(--trace)
    fi
    verilator --binary --timing "${trace_args[@]}" --top-module clock_block_tb --Mdir "$tmp/obj" \
        "$root/rtl/apple_fpga/rtl_single/clock_block.v" "$root/rtl/apple_fpga/verification/clock_block_tb.v"
    if [[ -n "$trace_output" ]]; then
        (cd "$tmp" && ./obj/Vclock_block_tb +dump)
    else
        (cd "$tmp" && ./obj/Vclock_block_tb)
    fi
else
    echo "Install Icarus Verilog or a timing-capable Verilator to run this test." >&2
    exit 1
fi
if [[ -n "$trace_output" ]]; then
    mkdir -p "$(dirname "$trace_output")"
    cp -- "$tmp/cpu-clock.vcd" "$trace_output"
fi
