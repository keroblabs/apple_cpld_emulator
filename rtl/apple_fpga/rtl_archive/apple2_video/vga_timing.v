// -----------------------------------------------------------------------------
// vga_timing — 640x480@60 Hz timing generator
//
// Source: apple2_video_design.md §5.
//
// All counters run in `clk` (100.7 MHz).  Pixel clock is a clock-enable
// (`pix_ce`) asserted every 4th `clk` (≈25.175 MHz when clk = 100.7 MHz).
//
// Mapping of 200 Apple lines onto 400 active VGA lines:
//   vc  0..39   : top border
//   vc 40..439  : active   apple_line = (vc-40)>>1
//   vc 440..479 : bottom border
//   vc 480..524 : vertical blanking
//
// v_scan_line[0] is the refill/replay phase bit (0 = refill, 1 = replay).
// -----------------------------------------------------------------------------
module vga_timing (
    input  wire        clk,
    input  wire        reset_n,

    output reg  [1:0]  pix_cnt,
    output wire        pix_ce,
    output reg  [9:0]  hc,        // 0..799
    output reg  [9:0]  vc,        // 0..524
    output wire        hsync,
    output wire        vsync,
    output wire        de,
    output wire [8:0]  v_scan_line,
    output wire        v_blanking,
    output wire        in_border,     // top/bottom border bands
    output wire        in_active,     // active Apple-paint region
    output reg         irq_vbl
);

    localparam H_ACTIVE = 10'd640;
    localparam H_FP     = 10'd16;
    localparam H_SYNC   = 10'd96;
    localparam H_TOTAL  = 10'd800;
    localparam V_ACTIVE = 10'd480;
    localparam V_FP     = 10'd10;
    localparam V_SYNC   = 10'd2;
    localparam V_TOTAL  = 10'd525;

    // -------------------------------------------------------------------------
    // Pixel clock-enable
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) pix_cnt <= 2'b00;
        else          pix_cnt <= pix_cnt + 2'b01;
    end
    assign pix_ce = (pix_cnt == 2'b11);   // one clk before counter wraps to 0

    // -------------------------------------------------------------------------
    // H / V counters
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            hc <= 10'd0;
            vc <= 10'd0;
        end else if (pix_ce) begin
            if (hc == H_TOTAL - 1) begin
                hc <= 10'd0;
                if (vc == V_TOTAL - 1) vc <= 10'd0;
                else                   vc <= vc + 10'd1;
            end else begin
                hc <= hc + 10'd1;
            end
        end
    end

    // -------------------------------------------------------------------------
    // Sync / DE
    //
    // 640x480@60 Hz: HSYNC active-low between hc=656..751 (front porch 16 +
    // active 640), VSYNC active-low between vc=490..491.
    // -------------------------------------------------------------------------
    wire hs_pulse = (hc >= (H_ACTIVE + H_FP)) &&
                    (hc <  (H_ACTIVE + H_FP + H_SYNC));
    wire vs_pulse = (vc >= (V_ACTIVE + V_FP)) &&
                    (vc <  (V_ACTIVE + V_FP + V_SYNC));

    assign hsync = ~hs_pulse;     // active-low
    assign vsync = ~vs_pulse;     // active-low
    assign de    = (hc < H_ACTIVE) && (vc < V_ACTIVE);

    // -------------------------------------------------------------------------
    // Border / active bands and exported scan line
    // -------------------------------------------------------------------------
    assign in_border  = (vc < 10'd40) || ((vc >= 10'd440) && (vc < V_ACTIVE));
    assign in_active  = (vc >= 10'd40) && (vc <  10'd440);
    assign v_blanking = (vc < 10'd40) || (vc >= 10'd440);
    assign v_scan_line = vc[8:0];

    // -------------------------------------------------------------------------
    // VBL interrupt — one-clk pulse at start of vertical blanking
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n)                          irq_vbl <= 1'b0;
        else if (pix_ce && (vc == V_ACTIVE) && (hc == 10'd0)) irq_vbl <= 1'b1;
        else                                   irq_vbl <= 1'b0;
    end

endmodule
