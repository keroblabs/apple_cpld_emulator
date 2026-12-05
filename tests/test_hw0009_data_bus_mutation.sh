#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="$(mktemp -d)"
cleanup() { rm -rf -- "$build_dir"; }
trap cleanup EXIT

rtl_dir="$repo_dir/rtl_single"
probe="$repo_dir/tests/hw0009_data_bus_oe_probe.cpp"
verilator="${VERILATOR_ROOT:-$HOME/Tools/verilator}/bin/verilator"
if [[ ! -x "$verilator" ]]; then
    verilator="$(command -v verilator || true)"
fi
if [[ -z "$verilator" || ! -x "$verilator" ]]; then
    echo "Cannot locate Verilator (VERILATOR_ROOT=${VERILATOR_ROOT:-unset})" >&2
    exit 2
fi
mkdir "$build_dir/clean" "$build_dir/mutated"
cp -- "$rtl_dir"/*.v "$build_dir/mutated/"
sed -i "s/assign DATA = cpld_data_drive ? cpld_data_out : 8'bzzzzzzzz;/assign DATA = CPU_RW ? cpld_data_out : 8'bzzzzzzzz;/" \
    "$build_dir/mutated/cpld_top.v"

"$verilator" --cc --exe --build -j 2 -Wno-UNUSEDPARAM --pins-inout-enables \
    -DVERILATOR_RUN \
    --top-module cpld_top --Mdir "$build_dir/clean" -I"$rtl_dir" \
    "$rtl_dir"/*.v "$probe" > "$build_dir/clean-build.log" 2>&1 || {
        cat "$build_dir/clean-build.log" >&2
        exit 1
    }
"$build_dir/clean/Vcpld_top" > "$build_dir/clean-probe.log" 2>&1

"$verilator" --cc --exe --build -j 2 -Wno-UNUSEDPARAM --pins-inout-enables \
    -DVERILATOR_RUN \
    --top-module cpld_top --Mdir "$build_dir/mutated" -I"$build_dir/mutated" \
    "$build_dir/mutated"/*.v "$probe" > "$build_dir/mutated-build.log" 2>&1 || {
        cat "$build_dir/mutated-build.log" >&2
        exit 1
    }
set +e
"$build_dir/mutated/Vcpld_top" > "$build_dir/mutated-probe.log" 2>&1
mutated_status=$?
set -e

if [[ $mutated_status -eq 0 ]] ||
   ! rg -q 'B07 mutation detected: actual CPLD output-enable violates the pin contract' \
       "$build_dir/mutated-probe.log"; then
    cat "$build_dir/mutated-probe.log"
    echo "FAIL: old unconditional DATA output-enable mutation escaped the raw pin test" >&2
    exit 1
fi

cat "$build_dir/clean-probe.log"
cat "$build_dir/mutated-probe.log"
echo "B07: clean RTL passed; old unconditional DATA mutation failed as required (exit $mutated_status)"
