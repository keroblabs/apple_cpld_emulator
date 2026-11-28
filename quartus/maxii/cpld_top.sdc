# EXPERIMENTAL clocks ONLY; NOT physical/timing sign-off.
# Nominal 14.318180 MHz oscillator (69.841279 ns) and its registered /14
# CPU clock. SPI retains the previous experimental 125 kHz constraint.
# The actual board clocks, I/O delays, setup/hold and CDC policy MUST be
# qualified against the schematic and connected W65C02S/STM32/SRAM/Flash.
create_clock -name CLK_14M -period 69.841279 [get_ports {CLK_14M}]
# Match the divider output register (Quartus hierarchy includes the entity
# and instance names). Do not silently accept an unconstrained CPU clock.
set phi0_reg [get_registers {*u_clock_block|PHI_0}]
if {[get_collection_size $phi0_reg] != 1} {
    error "Expected exactly one u_clock_block PHI_0 divider register"
}
create_generated_clock -name PHI_0 -source [get_ports {CLK_14M}] -divide_by 14 $phi0_reg
create_clock -name SPI_CLK -period 8000.000 [get_ports {spi_clk}]
# Intentionally no set_clock_groups -asynchronous: the SPI/PHI_0 mailbox
# transfers are not validated by simply hiding inter-clock paths.
# No fabricated pin locations, false paths, input or output delay values.
