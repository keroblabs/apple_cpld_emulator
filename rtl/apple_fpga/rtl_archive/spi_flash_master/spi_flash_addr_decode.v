// -----------------------------------------------------------------------------
// spi_flash_addr_decode — combinational $C0F0..$C0F6 decode for
// spi_flash_master.
//
// Design reference: docs/docs_design/spi_flash_master_design.md §9.1
// -----------------------------------------------------------------------------
module spi_flash_addr_decode (
    input  wire [7:0] cpu_addr,
    input  wire       cs_spi_flash,

    output wire       addr_data1,    // $C0F0 (temp SRAM byte port)
    output wire       addr_data2,    // $C0F1 (cmd  SRAM byte port)
    output wire       addr_taddr,    // $C0F2 (temp SRAM pointer)
    output wire       addr_clkdiv,   // $C0F3 (SCLK divider)
    output wire       addr_caddr,    // $C0F4 (cmd  SRAM pointer)
    output wire       addr_ctrl,     // $C0F5 (control / launch)
    output wire       addr_status,   // $C0F6 (status)
    output wire       any_decode     // OR of all seven (without cpu_rw qualifier)
);

    wire io = cs_spi_flash;

    assign addr_data1   = io && (cpu_addr == 8'hF0);
    assign addr_data2   = io && (cpu_addr == 8'hF1);
    assign addr_taddr   = io && (cpu_addr == 8'hF2);
    assign addr_clkdiv  = io && (cpu_addr == 8'hF3);
    assign addr_caddr   = io && (cpu_addr == 8'hF4);
    assign addr_ctrl    = io && (cpu_addr == 8'hF5);
    assign addr_status  = io && (cpu_addr == 8'hF6);

    assign any_decode   = addr_data1 | addr_data2 | addr_taddr | addr_clkdiv
                        | addr_caddr | addr_ctrl  | addr_status;

endmodule
