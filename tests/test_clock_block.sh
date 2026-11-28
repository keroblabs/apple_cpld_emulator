#!/usr/bin/env bash
set -Eeuo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if command -v iverilog >/dev/null && command -v vvp >/dev/null; then
    iverilog -g2012 -s clock_block_tb -o "$tmp/clock_tb" \
        "$root/rtl_single/clock_block.v" "$root/tests/clock_block_tb.v"
    vvp "$tmp/clock_tb"
elif command -v verilator >/dev/null; then
    verilator --binary --timing --top-module clock_block_tb --Mdir "$tmp/obj" \
        "$root/rtl_single/clock_block.v" "$root/tests/clock_block_tb.v"
    "$tmp/obj/Vclock_block_tb"
else
    echo "Install Icarus Verilog or a timing-capable Verilator to run this test." >&2
    exit 1
fi
