#!/usr/bin/env bash
set -Eeuo pipefail
ulimit -c 0

repo_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
evidence_dir=${EM0001_MUTATION_EVIDENCE_DIR:-"$repo_dir/docs/verification/CPLD-EM-0001/mutations"}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$evidence_dir"
summary="$evidence_dir/production-results.txt"
: > "$summary"

run_mutation() {
    local name=$1 target=$2 expected=$3 rtl_dir="$tmp/$1/rtl"
    mkdir -p "$rtl_dir"
    cp -- "$repo_dir/rtl/apple_fpga/rtl_single/"*.v "$rtl_dir/"

    if [[ "$name" == missing_sram_read_driver ]]; then
        python3 - "$rtl_dir/mmu_addr.v" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
old = "wire        read_phase_valid    = RESET & DMA_N & PH3;"
new = "wire        read_phase_valid    = RESET & DMA_N & PHI_0;"
if text.count(old) != 1:
    raise SystemExit("missing SRAM driver mutation: expected one PH3 read-phase gate")
path.write_text(text.replace(old, new))
PY
    elif [[ "$name" == missing_cpld_read_driver ]]; then
        python3 - "$rtl_dir/cpld_top.v" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
old = "wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PH3;"
new = "wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PHI_0;"
if text.count(old) != 1:
    raise SystemExit("missing CPLD driver mutation: expected one PH3 output gate")
path.write_text(text.replace(old, new))
PY
    else
        echo "Unknown production mutation: $name" >&2
        return 2
    fi

    local log="$evidence_dir/$name-production.log"
    local status=0
    CPLD_RTL_DIR="$rtl_dir" \
        EM0001_PRODUCTION_PROBE_ONLY=1 \
        EM0001_PROBE_TARGET="$target" \
        bash "$repo_dir/emulators/apple_iie/emulator/onboard/verification/run_tests.sh" \
        > "$log" 2>&1 || status=$?

    if [[ $status -eq 0 ]] || \
       ! rg -Fq -- "Production CPU completion probe target=" "$log" || \
       ! rg -Fq -- "CPU_BUS_VALID=1" "$log" || \
       ! rg -Fq -- "$expected" "$log"; then
        cat "$log"
        echo "FAIL: $name did not fail at the production CPU completion boundary" >&2
        return 1
    fi

    cat "$log"
    printf 'PASS %s (exit %s; production completion rejected the missing driver)\n' \
        "$name" "$status" | tee -a "$summary"
}

run_mutation missing_sram_read_driver sram \
    "selected SRAM read lacks physical BUS_RD_N"
run_mutation missing_cpld_read_driver cpld \
    "selected IOU read has no CPLD driver"
echo "EM-0001: production CPU completion rejected both missing read drivers" | tee -a "$summary"
