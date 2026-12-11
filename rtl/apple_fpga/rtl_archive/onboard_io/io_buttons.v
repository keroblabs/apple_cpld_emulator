// -----------------------------------------------------------------------------
// io_buttons — Button override + $C060-$C067 input MUX byte producer.
//
// SPI 0x06 D[2:0] OR-overrides the three physical buttons. The $C060-$C067
// read MUX is a function of cpu_addr[2:0] selecting cassette_in, buttons, or
// paddle-active flags onto bit 7 of input_mux_dout.
// -----------------------------------------------------------------------------

module io_buttons (
    input  wire        clk,
    input  wire        reset_n,

    input  wire        spi_frame_valid,
    input  wire [4:0]  spi_addr,
    /* verilator lint_off UNUSEDSIGNAL */
    input  wire [10:0] spi_data,
    /* verilator lint_on UNUSEDSIGNAL */

    input  wire        btn0,
    input  wire        btn1,
    input  wire        btn2,
    input  wire        cassette_in,
    input  wire [3:0]  pdl_active,

    input  wire [2:0]  cpu_addr_lo3,       // cpu_addr[2:0] (input MUX selector)
    output reg  [7:0]  input_mux_dout
);

reg [2:0] btn_override;

always @(posedge clk or negedge reset_n) begin
    if (!reset_n)                                     btn_override <= 3'b0;
    else if (spi_frame_valid && spi_addr == 5'h06)    btn_override <= spi_data[2:0];
end

wire eff_btn0 = btn0 | btn_override[0];
wire eff_btn1 = btn1 | btn_override[1];
wire eff_btn2 = btn2 | btn_override[2];

always @(*) begin
    case (cpu_addr_lo3)
        3'd0: input_mux_dout = {cassette_in,   7'b0};
        3'd1: input_mux_dout = {eff_btn0,      7'b0};
        3'd2: input_mux_dout = {eff_btn1,      7'b0};
        3'd3: input_mux_dout = {eff_btn2,      7'b0};
        3'd4: input_mux_dout = {pdl_active[0], 7'b0};
        3'd5: input_mux_dout = {pdl_active[1], 7'b0};
        3'd6: input_mux_dout = {pdl_active[2], 7'b0};
        3'd7: input_mux_dout = {pdl_active[3], 7'b0};
    endcase
end

endmodule
