#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")/../../.." && pwd)"
tmp_dir="$(mktemp -d)"
trap 'rm -rf -- "$tmp_dir"' EXIT
rtl_dir="$repo_dir/rtl/apple_fpga/rtl_single"
probe="$repo_dir/rtl/apple_fpga/verification/hw0010_bank7_mutation_probe.cpp"
verilator="${VERILATOR_ROOT:-$HOME/Tools/verilator}/bin/verilator"
if [[ ! -x "$verilator" ]]; then
    verilator="$(command -v verilator || true)"
fi
if [[ -z "$verilator" || ! -x "$verilator" ]]; then
    echo "Cannot locate Verilator (VERILATOR_ROOT=${VERILATOR_ROOT:-unset})" >&2
    exit 2
fi

build_probe() {
    local name="$1"
    local source_dir="$tmp_dir/$name/rtl"
    local object_dir="$tmp_dir/$name/obj"
    mkdir -p "$source_dir" "$object_dir"
    cp -- "$rtl_dir"/*.v "$source_dir/"

    if [[ "$name" == "broken_alias" || "$name" == "broken_guard" ]]; then
        python3 - "$source_dir/mmu_addr.v" "$name" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
kind = sys.argv[2]
text = path.read_text()
original_alias = """wire        aux_bank_invalid    = (aux_bank_select_r == 3'd7) |
                                  ((aux_bank_select_r == 3'd6) & ~BOOT_ACTIVE);"""
broken_alias = "wire        aux_bank_invalid    = (aux_bank_select_r == 3'd7);"
if text.count(original_alias) != 1:
    raise SystemExit("could not isolate AUX6 post-bootstrap alias for mutation")
text = text.replace(original_alias, broken_alias)
if kind == "broken_guard":
    original_guard = "wire bank7_write_allowed = BOOT_ACTIVE & ram_enabled & addr_16 &"
    broken_guard = "wire bank7_write_allowed = ram_enabled & addr_16 &"
    if text.count(original_guard) != 1:
        raise SystemExit("could not isolate bank-7 WE guard for mutation")
    text = text.replace(original_guard, broken_guard)
path.write_text(text)
PY
    fi

    "$verilator" --cc --exe --build -j 2 -Wno-UNUSEDPARAM --pins-inout-enables \
        --top-module cpld_top --Mdir "$object_dir" \
        -I"$source_dir" "$source_dir"/*.v "$probe" \
        > "$tmp_dir/$name-build.log" 2>&1 || {
            cat "$tmp_dir/$name-build.log" >&2
            return 1
        }
}

build_probe clean
"$tmp_dir/clean/obj/Vcpld_top" > "$tmp_dir/clean.log" 2>&1
cat "$tmp_dir/clean.log"

build_probe broken_alias
set +e
"$tmp_dir/broken_alias/obj/Vcpld_top" > "$tmp_dir/broken_alias.log" 2>&1
alias_status=$?
set -e
if [[ $alias_status -eq 0 ]] ||
   ! rg -q 'Scoped bad-alias fixture: physical bank 7 was reached, but RTL kept WE_N high' \
       "$tmp_dir/broken_alias.log"; then
    cat "$tmp_dir/broken_alias.log"
    echo "FAIL: independent bank-7 protection check did not catch the broken alias fixture" >&2
    exit 1
fi
cat "$tmp_dir/broken_alias.log"

build_probe broken_guard
set +e
"$tmp_dir/broken_guard/obj/Vcpld_top" > "$tmp_dir/broken_guard.log" 2>&1
guard_status=$?
set -e
if [[ $guard_status -eq 0 ]] ||
   ! rg -q 'Scoped write-guard mutation detected: post-bootstrap bank-7 WE_N asserted' \
       "$tmp_dir/broken_guard.log"; then
    cat "$tmp_dir/broken_guard.log"
    echo "FAIL: post-bootstrap bank-7 WE guard mutation escaped the pin probe" >&2
    exit 1
fi
cat "$tmp_dir/broken_guard.log"
echo "CPLD-HW-0010 mutation checks: clean RTL passed; bad alias and bad WE guard were detected"
