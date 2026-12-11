#!/usr/bin/env bash
# Hosted Apple model; use the same explicit source list as the MAX II fitter.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
rtl="$root/rtl/apple_fpga/rtl_single"
out="$root/rtl/build/apple_fpga/rtl_single/obj_dir"
export VERILATOR_ROOT="${VERILATOR_ROOT:-$HOME/Tools/verilator}"
verilator="$VERILATOR_ROOT/bin/verilator"
if [[ ! -x "$verilator" ]]; then verilator=$(command -v verilator); fi
mapfile -t sources < <(sed -n 's|^set_global_assignment -name VERILOG_FILE ../../rtl/apple_fpga/rtl_single/||p' "$root/quartus/maxii/cpld_top.qsf")
(( ${#sources[@]} > 0 )) || { echo "No MAX II RTL source list" >&2; exit 2; }
for source in "${sources[@]}"; do
    [[ "$source" =~ ^[a-zA-Z0-9_]+\.v$ && -s "$rtl/$source" ]] || { echo "Missing or invalid RTL source: $source" >&2; exit 2; }
done
mkdir -p "$out"
cd "$rtl"
"$verilator" --cc --build --top-module cpld_top --Mdir "$out" \
    -Wall -Wno-UNUSEDPARAM --pins-inout-enables \
    -D_DEBUG_GPIO -DEXTERNAL_CPU -DEXTERNAL_MEMORY \
    -I"$VERILATOR_ROOT/include" "${sources[@]}"
echo "Verilated Apple model: $out"
