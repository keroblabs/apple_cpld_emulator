// -----------------------------------------------------------------------------
// char_rom — 4 KB Apple IIe primary + alternate character ROM (synchronous).
//
// Replaces the archive baseline rtl_archive/charmap_space.v.
//
// Address map (per apple2_video_design §8.1):
//   address[11]   = SW_ALTCHAR
//   address[10]   = char_byte[7] & ~flash_clk          (inverse / flashing)
//   address[9]    = char_byte[6] & (char_byte[7] | SW_ALTCHAR)
//   address[8:3]  = char_byte[5:0]
//   address[2:0]  = video_char_line[2:0]
//
// One BRAM18 inferred.  q is registered (1-cycle read latency).
// -----------------------------------------------------------------------------
module char_rom (
    input  wire        clock,
    input  wire [11:0] address,
    input  wire        rden,
    output reg  [7:0]  q
);

    reg [7:0] char_buffer [0:4095];

    initial begin
        $readmemh("charmap.hex", char_buffer);
    end

    always @(posedge clock) begin
        if (rden) q <= char_buffer[address];
    end

endmodule
