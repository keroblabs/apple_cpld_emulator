# EXPERIMENTAL clocks ONLY; NOT physical/timing sign-off.
# Nominal 14.318180 MHz oscillator (69.841279 ns) and its registered /14
# CPU clock. SPI pins are asynchronous data/control inputs, not a clock.
# The actual board clocks, I/O delays, setup/hold and CDC policy MUST be
# qualified against the schematic and connected W65C02S/STM32/SRAM/Flash.
create_clock -name CLK_14M -period 69.841279 [get_ports {CLK_14M}]
# Match the divider output register (Quartus hierarchy includes the entity
# and instance names). Do not silently accept an unconstrained CPU clock.
set phi0_reg [get_registers {*u_clock_block|PHI_0}]
if {[get_collection_size $phi0_reg] != 1} {
    error "Expected exactly one u_clock_block PHI_0 divider register"
}
# SDC edge numbers count rising and falling transitions separately. The /14
# divider starts low and toggles on CLK_14M rising edges 7, 14 and 21.
create_generated_clock -name PHI_0 -source [get_ports {CLK_14M}] -edges {13 27 41} $phi0_reg
# PH3 is the same 50% phase delayed by one complete CLK_14M period. In the
# current MAX II synthesis Quartus merges its register with slot_control's
# identical sampled-PHI_0 register. Prefer that retained node so the normal
# fitted design has no ignored-filter warning; retain the named PH3 fallback
# for synthesis flows that do not perform this equivalent-register merge.
# The edge list is shifted by two master-clock edges.
set ph3_reg [get_registers {*U_slot_control|phi0_sampled}]
if {[get_collection_size $ph3_reg] == 0} {
    set ph3_reg [get_registers {*u_clock_block|PH3}]
}
if {[get_collection_size $ph3_reg] != 1} {
    error "Expected exactly one PH3 delay register (sampled-PHI0 equivalent or u_clock_block PH3)"
}
create_generated_clock -name PH3 -source [get_ports {CLK_14M}] -edges {15 29 43} $ph3_reg
# Only the asynchronous input-to-first-stage arcs are excepted. The second
# synchronizer stages and every functional path remain timed by CLK_14M.
set spi_cs_first [get_registers {*u_spi_iface|spi_cs_sync[0]}]
set spi_clk_first [get_registers {*u_spi_iface|spi_clk_sync[0]}]
set spi_mosi_first [get_registers {*u_spi_iface|spi_mosi_sync[0]}]
if {[get_collection_size $spi_cs_first] != 1 ||
    [get_collection_size $spi_clk_first] != 1 ||
    [get_collection_size $spi_mosi_first] != 1} {
    error "Expected exactly three first-stage SPI input synchronizer registers"
}
set spi_input_first_stages [add_to_collection $spi_cs_first $spi_clk_first]
set spi_input_first_stages [add_to_collection $spi_input_first_stages $spi_mosi_first]
set_false_path -from [get_ports {spi_cs spi_clk spi_mosi}] -to $spi_input_first_stages
# Intentionally no SPI clock, clock group, bundled-data exception, or broad
# false path. Pin setup/hold and output timing remain unqualified until actual
# board constraints and the external controller timing contract are supplied.
