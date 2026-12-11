// -----------------------------------------------------------------------------
// apple2_video — Top-level Apple II / IIGS video generator
//
// Composes the sub-modules under rtl/apple2_video/ plus the on-chip
// character ROM (rtl/char_rom.v + rtl/charmap.hex).
//
// External port contract: docs/docs_design/apple2_video_design.md §3.
//
// Sub-module map (matching design doc §4):
//   vga_timing      §5   HSYNC/VSYNC/DE + v_scan_line + pix_ce
//   pixel_fifo      §6   32-bit × 64-word FIFO
//   snoop_unit      §7   CPU-write snoop → SCB / palette BRAM
//   scb_bram        §7.2 256 × 8 SCB store
//   palette_bram    §7.3 256 × 12 palette store
//   char_rom        §8   4 KB character ROM
//   legacy_renderer §9   TEXT/LORES/HIRES/DHIRES pixel producer
//   shr_renderer    §10  SHR 320/640 pixel producer
//   mode_mux        §11  Select legacy vs. SHR
//   rgb_out         §12  Output flop stage
// -----------------------------------------------------------------------------
module apple2_video (
    input  wire        clk,
    input  wire        reset_n,

    // -------- CPU bus snoop (write-only, passive) --------
    input  wire [23:0] cpu_addr,
    input  wire [7:0]  cpu_din,
    input  wire        cpu_rw,
    input  wire        cpu_write_stb,

    // -------- Pixel FIFO from memory controller --------
    input  wire [31:0] video_data_in,
    input  wire        video_data_valid,
    output wire        video_data_req,
    output wire [8:0]  v_scan_line,
    output wire        v_blanking,

    // -------- Tags from memory controller --------
    input  wire        SW_HIRES_in,
    input  wire        SW_TEXT_in,
    input  wire [2:0]  video_char_line,

    // -------- Soft switches --------
    input  wire        SW_80COL,
    input  wire        SW_80VID,
    input  wire        SW_ALTCHAR,
    input  wire        SW_PAGE2,
    input  wire        SW_MIXED,
    input  wire        SW_AN3,
    input  wire        SW_SHR_EN,
    input  wire        SW_SHR_MONO,
    input  wire        SW_MONOCOLOR,
    input  wire [7:0]  SW_TBCOLOR,

    // -------- Interrupts --------
    output wire        irq_vbl,
    output wire        irq_scanline,

    // -------- VGA output --------
    output wire [3:0]  vga_r,
    output wire [3:0]  vga_g,
    output wire [3:0]  vga_b,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire        vga_de,

    // -------- Verification / monitoring --------
    // Raw VGA line counter (0..524). `v_scan_line` above exposes only
    // the lower 9 bits; `vc` is the full 10-bit counter used by the
    // vga_timing sub-module and referenced by the top-level test plan.
    output wire [9:0]  vc_out
);

    // -------------------------------------------------------------------------
    // VGA timing
    // -------------------------------------------------------------------------
    wire [1:0] pix_cnt;
    wire       pix_ce;
    wire [9:0] hc, vc;
    wire       hsync_w, vsync_w, de_w;
    wire       in_border, in_active;
    wire       v_blank_w;

    vga_timing u_timing (
        .clk         (clk),
        .reset_n     (reset_n),
        .pix_cnt     (pix_cnt),
        .pix_ce      (pix_ce),
        .hc          (hc),
        .vc          (vc),
        .hsync       (hsync_w),
        .vsync       (vsync_w),
        .de          (de_w),
        .v_scan_line (v_scan_line),
        .v_blanking  (v_blank_w),
        .in_border   (in_border),
        .in_active   (in_active),
        .irq_vbl     (irq_vbl)
    );
    assign v_blanking = v_blank_w;

    // Expose the raw 10-bit VGA line counter for verification / external
    // monitoring (see docs/docs_design/apple2_top_test_plan.md TC-VID-02/03).
    assign vc_out = vc;

    wire h_active = (hc < 10'd640);

    // -------------------------------------------------------------------------
    // Flash clock (~2 Hz) — divide VSYNC pulse counter by 16
    // -------------------------------------------------------------------------
    reg [4:0] flash_div;
    reg       flash_clk_r;
    reg       vsync_q;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            flash_div   <= 5'd0;
            flash_clk_r <= 1'b0;
            vsync_q     <= 1'b1;
        end else begin
            vsync_q <= hsync_w;   // dummy: use hsync only to suppress unused-warn
            if (irq_vbl) begin
                if (flash_div == 5'd15) begin
                    flash_div   <= 5'd0;
                    flash_clk_r <= ~flash_clk_r;
                end else begin
                    flash_div <= flash_div + 5'd1;
                end
            end
        end
    end
    wire flash_clk = flash_clk_r;

    // -------------------------------------------------------------------------
    // Pixel FIFO + reset on mode switch
    // -------------------------------------------------------------------------
    wire fifo_pop_legacy, fifo_pop_shr;
    wire [31:0] fifo_dout;
    wire fifo_empty, fifo_full;

    // Mode-switch flush
    reg SW_SHR_EN_q;
    reg fifo_reset_r;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            SW_SHR_EN_q  <= 1'b0;
            fifo_reset_r <= 1'b0;
        end else begin
            SW_SHR_EN_q  <= SW_SHR_EN;
            fifo_reset_r <= (SW_SHR_EN ^ SW_SHR_EN_q);
        end
    end

    wire fifo_pop = SW_SHR_EN ? fifo_pop_shr : fifo_pop_legacy;
    wire fifo_enable = ~v_blank_w;     // memory controller idles in blanking

    pixel_fifo u_fifo (
        .clk        (clk),
        .reset_n    (reset_n),
        .fifo_reset (fifo_reset_r),
        .din        (video_data_in),
        .wr_en      (video_data_valid),
        .data_req   (video_data_req),
        .enable     (fifo_enable),
        .rd_en      (fifo_pop),
        .dout       (fifo_dout),
        .empty      (fifo_empty),
        .full       (fifo_full)
    );

    // -------------------------------------------------------------------------
    // Snoop unit + SCB BRAM + Palette BRAM
    // -------------------------------------------------------------------------
    wire        scb_wr_en;
    wire [7:0]  scb_wr_addr, scb_wr_data;
    wire        pal_wr_en;
    wire [7:0]  pal_wr_addr;
    wire [3:0]  pal_wr_data_r;
    wire [7:0]  pal_wr_data_gb;
    wire        pal_wr_mask_r, pal_wr_mask_gb;

    snoop_unit u_snoop (
        .clk            (clk),
        .reset_n        (reset_n),
        .cpu_addr       (cpu_addr),
        .cpu_din        (cpu_din),
        .cpu_rw         (cpu_rw),
        .cpu_write_stb  (cpu_write_stb),
        .scb_wr_en      (scb_wr_en),
        .scb_wr_addr    (scb_wr_addr),
        .scb_wr_data    (scb_wr_data),
        .pal_wr_en      (pal_wr_en),
        .pal_wr_addr    (pal_wr_addr),
        .pal_wr_data_r  (pal_wr_data_r),
        .pal_wr_data_gb (pal_wr_data_gb),
        .pal_wr_mask_r  (pal_wr_mask_r),
        .pal_wr_mask_gb (pal_wr_mask_gb)
    );

    wire [7:0] scb_rd_addr;
    wire [7:0] scb_rd_data;
    scb_bram u_scb (
        .clk     (clk),
        .reset_n (reset_n),
        .wr_en   (scb_wr_en),
        .wr_addr (scb_wr_addr),
        .wr_data (scb_wr_data),
        .rd_addr (scb_rd_addr),
        .rd_data (scb_rd_data)
    );

    wire [7:0]  pal_rd_addr;
    wire [11:0] pal_rd_data;
    palette_bram u_palette (
        .clk           (clk),
        .reset_n       (reset_n),
        .wr_en         (pal_wr_en),
        .wr_addr       (pal_wr_addr),
        .wr_data_r     (pal_wr_data_r),
        .wr_data_gb    (pal_wr_data_gb),
        .wr_mask_r     (pal_wr_mask_r),
        .wr_mask_gb    (pal_wr_mask_gb),
        .rd_addr       (pal_rd_addr),
        .rd_data       (pal_rd_data)
    );

    // -------------------------------------------------------------------------
    // Character ROM
    // -------------------------------------------------------------------------
    wire [11:0] char_rom_addr;
    wire        char_rom_rden;
    wire [7:0]  char_rom_q;
    char_rom u_char_rom (
        .clock   (clk),
        .address (char_rom_addr),
        .rden    (char_rom_rden),
        .q       (char_rom_q)
    );

    // -------------------------------------------------------------------------
    // Legacy renderer
    // -------------------------------------------------------------------------
    wire [3:0] legacy_pixel_w;
    wire       legacy_pixel_valid_w;
    legacy_renderer u_legacy (
        .clk                (clk),
        .reset_n            (reset_n),
        .pix_ce             (pix_ce),
        .in_active          (in_active),
        .de                 (de_w),
        .h_active           (h_active),
        .hc                 (hc),
        .SW_HIRES_in        (SW_HIRES_in),
        .SW_TEXT_in         (SW_TEXT_in),
        .SW_80VID           (SW_80VID),
        .SW_AN3             (SW_AN3),
        .SW_ALTCHAR         (SW_ALTCHAR),
        .SW_TBCOLOR         (SW_TBCOLOR),
        .video_char_line    (video_char_line),
        .fifo_dout          (fifo_dout),
        .fifo_empty         (fifo_empty),
        .fifo_pop           (fifo_pop_legacy),
        .char_rom_addr      (char_rom_addr),
        .char_rom_rden      (char_rom_rden),
        .char_rom_q         (char_rom_q),
        .flash_clk          (flash_clk),
        .legacy_pixel       (legacy_pixel_w),
        .legacy_pixel_valid (legacy_pixel_valid_w)
    );

    // -------------------------------------------------------------------------
    // SHR renderer
    // -------------------------------------------------------------------------
    wire [11:0] shr_pixel_w;
    wire        shr_pixel_valid_w;
    shr_renderer u_shr (
        .clk             (clk),
        .reset_n         (reset_n),
        .pix_ce          (pix_ce),
        .in_active       (in_active),
        .de              (de_w),
        .hc              (hc),
        .vc              (vc),
        .v_scan_line     (v_scan_line),
        .SW_SHR_EN       (SW_SHR_EN),
        .SW_SHR_MONO     (SW_SHR_MONO),
        .scb_rd_addr     (scb_rd_addr),
        .scb_rd_data     (scb_rd_data),
        .pal_rd_addr     (pal_rd_addr),
        .pal_rd_data     (pal_rd_data),
        .fifo_dout       (fifo_dout),
        .fifo_empty      (fifo_empty),
        .fifo_pop        (fifo_pop_shr),
        .shr_pixel       (shr_pixel_w),
        .shr_pixel_valid (shr_pixel_valid_w),
        .irq_scanline    (irq_scanline)
    );

    // -------------------------------------------------------------------------
    // Mode mux + RGB output
    // -------------------------------------------------------------------------
    wire [11:0] rgb_w;
    mode_mux u_mux (
        .clk                (clk),
        .reset_n            (reset_n),
        .SW_SHR_EN          (SW_SHR_EN),
        .SW_MONOCOLOR       (SW_MONOCOLOR),
        .hc                 (hc),
        .vc                 (vc),
        .in_active          (in_active),
        .legacy_pixel       (legacy_pixel_w),
        .legacy_pixel_valid (legacy_pixel_valid_w),
        .shr_pixel          (shr_pixel_w),
        .shr_pixel_valid    (shr_pixel_valid_w),
        .rgb_out            (rgb_w)
    );

    rgb_out u_rgb_out (
        .clk       (clk),
        .reset_n   (reset_n),
        .rgb_in    (rgb_w),
        .hsync_in  (hsync_w),
        .vsync_in  (vsync_w),
        .de_in     (de_w),
        .vga_r     (vga_r),
        .vga_g     (vga_g),
        .vga_b     (vga_b),
        .vga_hsync (vga_hsync),
        .vga_vsync (vga_vsync),
        .vga_de    (vga_de)
    );

    // Suppress unused-input lint warnings on currently-informational inputs
    wire _unused_ok = &{1'b0, SW_80COL, SW_PAGE2, SW_MIXED, pix_cnt, in_border,
                        fifo_full, vsync_q, fifo_reset_r, SW_SHR_EN_q};

endmodule
