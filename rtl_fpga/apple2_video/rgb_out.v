// -----------------------------------------------------------------------------
// rgb_out — Final VGA output flop stage
//
// Source: apple2_video_design.md §12.  Registers RGB444 and the three
// sync/DE signals onto the output pads.
// -----------------------------------------------------------------------------
module rgb_out (
    input  wire        clk,
    input  wire        reset_n,

    input  wire [11:0] rgb_in,        // {R[3:0], G[3:0], B[3:0]}
    input  wire        hsync_in,
    input  wire        vsync_in,
    input  wire        de_in,

    output reg  [3:0]  vga_r,
    output reg  [3:0]  vga_g,
    output reg  [3:0]  vga_b,
    output reg         vga_hsync,
    output reg         vga_vsync,
    output reg         vga_de
);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            vga_r     <= 4'h0;
            vga_g     <= 4'h0;
            vga_b     <= 4'h0;
            vga_hsync <= 1'b1;     // active-low: inactive at reset
            vga_vsync <= 1'b1;
            vga_de    <= 1'b0;
        end else begin
            vga_r     <= rgb_in[11:8];
            vga_g     <= rgb_in[7:4];
            vga_b     <= rgb_in[3:0];
            vga_hsync <= hsync_in;
            vga_vsync <= vsync_in;
            vga_de    <= de_in;
        end
    end

endmodule
