// -----------------------------------------------------------------------------
// io_addr_decode — combinational $C0xx sub-region decode for onboard_io.
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md §15.3
// -----------------------------------------------------------------------------

module io_addr_decode (
    input  wire [7:0] cpu_addr,
    input  wire       cs_onboard_io,

    output wire       addr_kbd_data,    // $C000 (read)
    output wire       addr_kbd_clr,     // $C010-$C01F (any access; CPU clear)
    output wire       addr_kbd_strb,    // $C010 (read)
    output wire       addr_cass,        // $C020-$C02F
    output wire       addr_spkr,        // $C030-$C03F
    output wire       addr_input,       // $C060-$C067
    output wire       addr_pdl_trig,    // $C070-$C07F (any access — §6.4)
    output wire       addr_comm_data,   // $C0x6 for x in {9,A,C,D}
    output wire       addr_comm_stat,   // $C0x7 for x in {9,A,C,D}
    output wire [1:0] comm_ch_sel
);

wire io_ss = cs_onboard_io;

assign addr_kbd_data = io_ss && (cpu_addr[7:0] == 8'h00);
assign addr_kbd_clr  = io_ss && (cpu_addr[7:4] == 4'h1);
assign addr_kbd_strb = io_ss && (cpu_addr[7:0] == 8'h10);
assign addr_cass     = io_ss && (cpu_addr[7:4] == 4'h2);
assign addr_spkr     = io_ss && (cpu_addr[7:4] == 4'h3);
assign addr_input    = io_ss && (cpu_addr[7:3] == 5'b01100);
assign addr_pdl_trig = io_ss && (cpu_addr[7:4] == 4'h7);

wire comm_match = (cpu_addr[7:4] == 4'h9) || (cpu_addr[7:4] == 4'hA) ||
                  (cpu_addr[7:4] == 4'hC) || (cpu_addr[7:4] == 4'hD);
assign addr_comm_data = io_ss && comm_match && (cpu_addr[3:0] == 4'h6);
assign addr_comm_stat = io_ss && comm_match && (cpu_addr[3:0] == 4'h7);

assign comm_ch_sel = (cpu_addr[7:4] == 4'h9) ? 2'd0 :
                     (cpu_addr[7:4] == 4'hA) ? 2'd1 :
                     (cpu_addr[7:4] == 4'hC) ? 2'd2 : 2'd3;

endmodule
