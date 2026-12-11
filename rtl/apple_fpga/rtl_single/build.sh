#-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -fno-dfg-pre-inline
export VERILATOR_ROOT="$HOME/Tools/verilator/"
export PROJECT_DEFINES="-D_DEBUG_GPIO -DEXTERNAL_CPU -DEXTERNAL_MEMORY"

mkdir -p "$(dirname "$0")/../../build/apple_fpga/rtl_single/obj_dir"
verilator  --cc --build --Mdir "$(cd "$(dirname "$0")/../../build/apple_fpga/rtl_single/obj_dir" && pwd)" -Wall -Wno-UNUSEDPARAM --pins-inout-enables $PROJECT_DEFINES -I$VERILATOR_ROOT/include $1
