#!/usr/bin/env bash
# CPLD-BLD-0002: streamed over SSH and run INSIDE devel-rtl.
set -Eeuo pipefail

[[ $# == 2 ]] || { echo "Expected WORKDIR PART" >&2; exit 2; }
workdir=$1
part=$2
case "$part" in
    EPM240T100C5|EPM570T100C5|EPM570T144C5) ;;
    *) echo "Unsupported MAX II target: $part" >&2; exit 2 ;;
esac
[[ -d "$workdir/input/rtl/apple_fpga/rtl_single" && -d "$workdir/input/quartus/maxii" ]] || {
    echo "Incomplete source transfer" >&2; exit 2;
}
cd "$workdir"
mkdir -p artifacts
project_dir="$workdir/input/quartus/maxii"

# Always retain diagnostics and the effective project settings, on success OR
# failure. Generated files are copied OUT of the Quartus working directory;
# they never enter devel's Git checkout or contaminate a later build.
collect_artifacts() {
    local file
    shopt -s nullglob
    for file in "$project_dir"/cpld_top.{qpf,qsf,sdc} \
                "$project_dir"/*.rpt "$project_dir"/*.summary \
                "$project_dir"/output_files/*.{rpt,summary,pof,pin,jdi,smsg}; do
        [[ -f "$file" ]] || continue
        cp -f -- "$file" "$workdir/artifacts/" || true
    done
    shopt -u nullglob
}
trap collect_artifacts EXIT

[[ -s "$project_dir/cpld_top.qpf" && -s "$project_dir/cpld_top.qsf" && \
   -s "$project_dir/cpld_top.sdc" && -s "$project_dir/configure.tcl" ]] || {
    echo "Missing tracked Quartus project file" >&2; exit 2;
}
shopt -s nullglob
rtl_sources=(input/rtl/apple_fpga/rtl_single/*.v)
shopt -u nullglob
mapfile -t required_sources < <(
    sed -n 's|^set_global_assignment -name VERILOG_FILE ../../rtl/apple_fpga/rtl_single/\([^[:space:]]*\)$|\1|p' "$project_dir/cpld_top.qsf"
)
(("${#required_sources[@]}" > 0)) || {
    echo "Quartus project has no explicit Verilog dependencies" >&2; exit 2;
}
for source in "${required_sources[@]}"; do
    [[ -s "input/rtl/apple_fpga/rtl_single/$source" ]] || {
        echo "Missing Quartus RTL dependency: rtl/apple_fpga/rtl_single/$source" >&2; exit 2;
    }
done
[[ -s input/rtl/apple_fpga/rtl_single/cpld_top.v ]] || { echo "Missing cpld_top" >&2; exit 2; }

# Strongly prefer the installation verified on Fedora devel-rtl. A non-
# interactive SSH shell does NOT necessarily source ~/.bashrc.
if ! command -v quartus_sh >/dev/null 2>&1; then
    for candidate in "$HOME/Tools/intelFPGA_lite/25.1std/quartus/bin" \
                     "$HOME/intelFPGA_lite/25.1std/quartus/bin"; do
        if [[ -x "$candidate/quartus_sh" ]]; then
            export PATH="$candidate:$PATH"
            export QUARTUS_ROOTDIR="$candidate/.."
            break
        fi
    done
fi
command -v quartus_sh >/dev/null 2>&1 || {
    echo "Quartus not found in PATH or documented 25.1 installation" >&2
    exit 2
}
for tool in quartus_map quartus_fit quartus_asm quartus_sta; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "Missing Quartus tool: $tool" >&2
        exit 2
    }
done

{
    echo "Target: $part"
    echo "Top: cpld_top"
    echo "Host: $(hostname)"
    echo "Workdir: $workdir"
    quartus_sh --version
    quartus_map --version
    quartus_fit --version
    quartus_asm --version
    quartus_sta --version
} > artifacts/toolchain.txt 2>&1
sha256sum "${rtl_sources[@]}" input/quartus/maxii/*.{qpf,qsf,sdc,tcl} \
    > artifacts/sources.sha256

cd "$project_dir"
if ! quartus_sh -t configure.tcl "$part" \
    > "$workdir/artifacts/configure.log" 2>&1; then
    echo "Quartus project configuration failed (configure.log)" >&2
    exit 1
fi

run_step() {
    local step=$1
    local logfile="$workdir/artifacts/$step.log"
    shift
    printf '\n=== Quartus %s ===\n' "$step" >> "$workdir/artifacts/compile.log"
    if "$@" > "$logfile" 2>&1; then
        cat "$logfile" >> "$workdir/artifacts/compile.log"
        return 0
    fi
    cat "$logfile" >> "$workdir/artifacts/compile.log"
    echo "Quartus $step failed ($logfile)" >&2
    return 1
}

# Keep the standard analysis/map, fit, assembler and TimeQuest stages explicit.
# The production 256-byte ROM requires area-oriented register packing to fit
# this MAX II device; TimeQuest still reports every constrained timing path.
: > "$workdir/artifacts/compile.log"
if ! run_step map quartus_map cpld_top -c cpld_top \
    --read_settings_files=on --write_settings_files=off; then
    exit 1
fi
if ! run_step fit quartus_fit cpld_top -c cpld_top \
    --pack_register=minimize_area --read_settings_files=on \
    --write_settings_files=off; then
    exit 1
fi
if ! run_step asm quartus_asm cpld_top -c cpld_top \
    --read_settings_files=on --write_settings_files=off; then
    exit 1
fi
if ! run_step sta quartus_sta cpld_top -c cpld_top; then
    exit 1
fi
cat "$workdir/artifacts/"{map,fit,asm,sta}.log > "$workdir/artifacts/compile.log"
if [[ ! -s output_files/cpld_top.pof ]]; then
    echo "Quartus completed without expected nonempty MAX II POF" >&2
    exit 1
fi
echo "Quartus built $part; timing and pinout NOT approved."
