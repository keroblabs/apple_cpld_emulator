#-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -fno-dfg-pre-inline
export VERILATOR_ROOT="$HOME/Tools/verilator"
export PROJECT_DEFINES="-D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY"
$VERILATOR_ROOT/bin/verilator  --cc --build -Wall $PROJECT_DEFINES -I$VERILATOR_ROOT/include -Immu -Iapple2_video -Ionboard_io -Ispi_flash_master $1