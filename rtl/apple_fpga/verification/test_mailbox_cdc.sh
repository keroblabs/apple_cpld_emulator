#!/usr/bin/env bash
set -Eeuo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if command -v iverilog >/dev/null && command -v vvp >/dev/null; then
    iverilog -g2012 -s mailbox_cdc_tb -o "$tmp/tb" "$root/rtl/apple_fpga/rtl_single/clock_block.v" "$root/rtl/apple_fpga/rtl_single/spi_iface.v" "$root/rtl/apple_fpga/rtl_single/paddle_block.v" "$root/rtl/apple_fpga/verification/mailbox_cdc_tb.v"
    vvp "$tmp/tb"
elif command -v verilator >/dev/null; then
    verilator --binary --timing -Wno-TIMESCALEMOD --top-module mailbox_cdc_tb --Mdir "$tmp/obj" "$root/rtl/apple_fpga/rtl_single/clock_block.v" "$root/rtl/apple_fpga/rtl_single/spi_iface.v" "$root/rtl/apple_fpga/rtl_single/paddle_block.v" "$root/rtl/apple_fpga/verification/mailbox_cdc_tb.v"
    "$tmp/obj/Vmailbox_cdc_tb"
else
    echo "Install Icarus Verilog or timing-capable Verilator" >&2; exit 1
fi
