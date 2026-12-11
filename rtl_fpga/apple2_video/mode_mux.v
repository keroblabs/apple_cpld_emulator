// -----------------------------------------------------------------------------
// mode_mux — Select legacy vs. SHR pixel stream + border / mono override
//
// Source: apple2_video_design.md §11.
// -----------------------------------------------------------------------------
module mode_mux (
    input  wire        clk,
    input  wire        reset_n,

    input  wire        SW_SHR_EN,
    input  wire        SW_MONOCOLOR,

    input  wire [9:0]  hc,
    input  wire [9:0]  vc,
    input  wire        in_active,

    // Legacy path: 4-bit index → expand through 16×12 ROM
    input  wire [3:0]  legacy_pixel,
    input  wire        legacy_pixel_valid,

    // SHR path: direct 12-bit RGB
    input  wire [11:0] shr_pixel,
    input  wire        shr_pixel_valid,

    output reg  [11:0] rgb_out
);

    // -------------------------------------------------------------------------
    // Canonical Apple II 16-colour palette (RGB444).  Values from
    // apple2-standard-video-reference.md §5.2 (typical RGB approximations).
    // -------------------------------------------------------------------------
    reg [11:0] legacy_rgb;
    always @* begin
        case (legacy_pixel)
            4'h0: legacy_rgb = 12'h000;   // Black
            4'h1: legacy_rgb = 12'hA13;   // Magenta / Deep red
            4'h2: legacy_rgb = 12'h00A;   // Dark Blue
            4'h3: legacy_rgb = 12'hD2D;   // Purple
            4'h4: legacy_rgb = 12'h050;   // Dark Green
            4'h5: legacy_rgb = 12'h555;   // Dark Gray
            4'h6: legacy_rgb = 12'h22F;   // Medium Blue
            4'h7: legacy_rgb = 12'h6AF;   // Light Blue
            4'h8: legacy_rgb = 12'h850;   // Brown
            4'h9: legacy_rgb = 12'hF60;   // Orange
            4'hA: legacy_rgb = 12'hAAA;   // Light Gray
            4'hB: legacy_rgb = 12'hF9A;   // Pink
            4'hC: legacy_rgb = 12'h2F2;   // Light Green
            4'hD: legacy_rgb = 12'hFF0;   // Yellow
            4'hE: legacy_rgb = 12'h6FA;   // Aquamarine
            4'hF: legacy_rgb = 12'hFFF;   // White
        endcase
    end

    // Border / blanking force-black -----------------------------------------
    wire in_horiz_active = (hc < 10'd640);
    wire in_vga_active   = (vc < 10'd480);
    wire active          = in_horiz_active && in_vga_active && in_active;

    wire [11:0] sel = SW_SHR_EN
                      ? (shr_pixel_valid    ? shr_pixel  : 12'h000)
                      : (legacy_pixel_valid ? legacy_rgb : 12'h000);

    // Monochrome override (green phosphor): average RGB nibbles ≈ sum/3,
    // approximated as the top 4 bits of (R+G+B).
    reg [11:0] mono_rgb;
    /* verilator lint_off UNUSEDSIGNAL */
    always @* begin : mono_block
        reg [5:0] sum;
        sum = {2'b00, sel[11:8]} + {2'b00, sel[7:4]} + {2'b00, sel[3:0]};
        mono_rgb = {4'h0, sum[5:2], 4'h0};   // sum>>2 ≈ sum/3 for 4-bit RGB
    end
    /* verilator lint_on UNUSEDSIGNAL */

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            rgb_out <= 12'h000;
        end else begin
            if (!active)             rgb_out <= 12'h000;
            else if (SW_MONOCOLOR)   rgb_out <= mono_rgb;
            else                     rgb_out <= sel;
        end
    end

endmodule
