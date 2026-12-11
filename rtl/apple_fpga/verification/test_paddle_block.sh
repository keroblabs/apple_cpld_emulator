#!/usr/bin/env bash
set -Eeuo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if command -v iverilog >/dev/null && command -v vvp >/dev/null; then
    iverilog -g2012 -s paddle_block_tb -o "$tmp/tb" \
        "$root/rtl/apple_fpga/rtl_single/clock_block.v" "$root/rtl/apple_fpga/rtl_single/paddle_block.v" \
        "$root/rtl/apple_fpga/verification/paddle_block_tb.v"
    vvp "$tmp/tb"
elif command -v verilator >/dev/null; then
    verilator --binary --timing -Wno-TIMESCALEMOD --top-module paddle_block_tb \
        --Mdir "$tmp/obj" "$root/rtl/apple_fpga/rtl_single/clock_block.v" \
        "$root/rtl/apple_fpga/rtl_single/paddle_block.v" "$root/rtl/apple_fpga/verification/paddle_block_tb.v"
    "$tmp/obj/Vpaddle_block_tb"
else
    echo "Install Icarus Verilog or timing-capable Verilator" >&2; exit 1
fi
