#-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -fno-dfg-pre-inline
export VERILATOR_ROOT="$HOME/Tools/verilator/"
export PROJECT_DEFINES="-D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY"

# Keep the accepted flash-backed build as the default. Opt in for Stage 0.
if [ "${BOOT_STORAGE_POC:-0}" = 1 ]; then
    export PROJECT_DEFINES="$PROJECT_DEFINES -DBOOT_STORAGE_POC"
fi

verilator  --cc --build -Wall -Wno-UNUSEDPARAM --pins-inout-enables $PROJECT_DEFINES -I$VERILATOR_ROOT/include $1
