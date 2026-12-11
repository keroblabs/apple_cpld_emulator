// -----------------------------------------------------------------------------
// scb_bram — 256 x 8 single-port (1R/1W) SCB store for SHR
//
// Source: apple2_video_design.md §7.2.
//
// Indexing:
//   wr_addr = cpu_addr[7:0]  (SCB region is $9D00..$9DC7; only 200 bytes
//                              are meaningful but BRAM is sized 256 for
//                              friendly indexing).
//   rd_addr = current Apple line (0..199) from shr_renderer.
//
// Reset clears all entries to 0 — software is expected to initialise SCB
// before enabling SHR (same as real IIGS hardware).
// -----------------------------------------------------------------------------
module scb_bram (
    input  wire        clk,
    input  wire        reset_n,

    // Write port
    input  wire        wr_en,
    input  wire [7:0]  wr_addr,
    input  wire [7:0]  wr_data,

    // Read port
    input  wire [7:0]  rd_addr,
    output reg  [7:0]  rd_data
);

    reg [7:0] mem [0:255];

    integer i;
    initial begin
        for (i = 0; i < 256; i = i + 1) mem[i] = 8'h00;
    end

    // BRAM contents reset via the `initial` block above (power-on only,
    // matches Xilinx / Altera BRAM18 conventions).  No reset_n logic.
    always @(posedge clk) begin
        if (wr_en) mem[wr_addr] <= wr_data;
        rd_data <= mem[rd_addr];
    end

    // Acknowledge reset_n at the port (currently unused — BRAM is init-only)
    wire _unused_ok = &{1'b0, reset_n};

endmodule
