// -----------------------------------------------------------------------------
// palette_bram — 256 x 12-bit dual-port (1R/1W) palette store for SHR
//
// Source: apple2_video_design.md §7.3.
//
// Layout: 16 palettes × 16 colours, addressed as {palette_idx[3:0],
// color_idx[3:0]}.  CPU writes two bytes per colour:
//   wr_addr (CPU) = $9E00 + pal*32 + col*2 + half
//      half = cpu_addr[0]:
//         0 → byte = {0000, R[3:0]}   (high byte)
//         1 → byte = {G[3:0], B[3:0]} (low byte)
//
// The snoop_unit packs these into the 12-bit BRAM word.  Two-bytes-per-
// colour means a single CPU write only updates 4 (or 8) of the 12 bits;
// the other half stays as previously written.  This matches real IIGS
// behaviour (see §7.3).
//
// Implementation: 256 × 12 with byte-enables on the write side.
// -----------------------------------------------------------------------------
module palette_bram (
    input  wire        clk,
    input  wire        reset_n,

    // Write port (12-bit word with two write-mask halves)
    input  wire        wr_en,
    input  wire [7:0]  wr_addr,         // {palette[3:0], color[3:0]}
    input  wire [3:0]  wr_data_r,       // R nibble
    input  wire [7:0]  wr_data_gb,      // {G[3:0], B[3:0]}
    input  wire        wr_mask_r,       // 1 = update R nibble
    input  wire        wr_mask_gb,      // 1 = update GB byte

    // Read port
    input  wire [7:0]  rd_addr,
    output reg  [11:0] rd_data          // {R, G, B}
);

    reg [11:0] mem [0:255];

    integer i;
    initial begin
        for (i = 0; i < 256; i = i + 1) mem[i] = 12'h000;
    end

    // BRAM contents reset via the `initial` block above (power-on only).
    always @(posedge clk) begin
        if (wr_en) begin
            if (wr_mask_r)  mem[wr_addr][11:8] <= wr_data_r;
            if (wr_mask_gb) mem[wr_addr][7:0]  <= wr_data_gb;
        end
        rd_data <= mem[rd_addr];
    end

    wire _unused_ok = &{1'b0, reset_n};

endmodule
