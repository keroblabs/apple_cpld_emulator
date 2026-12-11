// -----------------------------------------------------------------------------
// io_keyboard — Apple II keyboard data + strobe latch.
//
// Priority: when SPI writes a new key in the same cycle as the CPU clears the
// strobe, the SPI set must win (design §10 note 5 / §12 #1). Achieved by
// ordering the NBAs so the SPI set appears last in the always block.
// -----------------------------------------------------------------------------

module io_keyboard (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        cpu_phi,
    input  wire        cpu_rw,
    input  wire        addr_kbd_clr,    // $C010-$C01F any-access (write clears strobe)

    input  wire        spi_frame_valid,
    input  wire [4:0]  spi_addr,
    /* verilator lint_off UNUSEDSIGNAL */
    input  wire [10:0] spi_data,
    /* verilator lint_on UNUSEDSIGNAL */

    output reg  [6:0]  kbd_data,
    output reg         kbd_strobe
);

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        kbd_data   <= 7'b0;
        kbd_strobe <= 1'b0;
    end else begin
        // CPU write to $C01x clears strobe (LOW priority).
        if (cpu_phi && addr_kbd_clr && !cpu_rw)
            kbd_strobe <= 1'b0;

        // SPI write to 0x00 sets new key + strobe (HIGH priority — LAST NBA wins).
        if (spi_frame_valid && spi_addr == 5'h00) begin
            kbd_data   <= spi_data[6:0];
            kbd_strobe <= 1'b1;
        end
    end
end

endmodule
