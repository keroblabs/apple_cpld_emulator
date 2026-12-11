// -----------------------------------------------------------------------------
// apple2_top — Top-level integration for Apple II / IIGS FPGA core
//
// Wires together:
//   apple2_memory     (rtl/apple2_memory.v)     — MMU, bus arbiter, video DMA,
//                                                  on-chip boot ROM
//   apple2_video      (rtl/apple2_video.v)      — VGA generator, character ROM,
//                                                  SHR SCB/palette snoop
//   softswitch        (rtl/softswitch.v)        — IIe/IIGS soft-switch register file
//   onboard_io        (rtl/onboard_io.v)        — keyboard, paddles, buttons,
//                                                  speaker, cassette, comm channels,
//                                                  Disk II controller (slot 6,
//                                                  $C0E0-$C0EF), SPI slave host
//                                                  (sub-modules under rtl/onboard_io/)
//   spi_flash_master  (rtl/spi_flash_master/)   — SPI-master controller for up to
//                                                  4 NOR-flash chips at $C0F0..$C0F6
//                                                  (sub-modules under rtl/spi_flash_master/)
//
// CPU read-data mux priority (only one *_bus_cs is high at any time):
//   spi_flash_master > onboard_io > softswitch > apple2_memory
//
// I/O qualifier:
//   apple2_memory.cs_C0XX is asserted whenever the CPU access targets the
//   $C0xx page (bank $00). It drives:
//     - softswitch.mem_dev_io          (decode qualifier)
//     - onboard_io.cs_onboard_io       (decode qualifier)
//     - spi_flash_master.cs_spi_flash  (decode qualifier)
//
// Bus-cycle pulse:
//   The MMU samples its own cpu_clk edge internally. Softswitch, onboard_io
//   and spi_flash_master require a one-clock pulse per CPU bus cycle. We
//   derive the pulse here (`cpu_phi_pulse`) and feed it to all three.
//
// References:
//   docs/docs_design/apple2_memory_design.md
//   docs/docs_design/apple2_video_design.md
//   docs/docs_design/softswitch_design.md
//   docs/docs_design/onboard_io_design_2026-03-23.md
//   docs/docs_design/spi_flash_master_design.md
//   docs/docs_architecture/apple2-disk-ii-reference.md   (Disk II hardware)
//   docs/docs_design/apple2_cosim_strategy.md            (Verilator + C co-sim)
// -----------------------------------------------------------------------------
module apple2_top (
    input  wire        clk,             // System clock (100.7 MHz)
    input  wire        reset_n,         // Active-low asynchronous reset

    // CPU bus (65816)
    input  wire        cpu_clk,         // CPU bus phase (level, not a clock domain)
    input  wire [23:0] cpu_addr,
    input  wire [7:0]  cpu_din,
    output wire [7:0]  cpu_dout,
    input  wire        cpu_rw,
    output wire        mem_ready,

    // Video status (informational — still exposed for external monitoring)
    output wire [31:0] video_data_out,
    output wire        video_data_valid,
    output wire [2:0]  video_char_line,
    output wire        SW_HIRES_out,
    output wire        SW_TEXT_out,
    output wire [9:0]  vc,               // Raw VGA line counter 0..524
                                         // (from apple2_video.vga_timing)

    // VGA pads (driven by apple2_video)
    output wire [3:0]  vga_r,
    output wire [3:0]  vga_g,
    output wire [3:0]  vga_b,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire        vga_de,

    // Video interrupts to the CPU
    output wire        irq_vbl,
    output wire        irq_scanline,

    // SDRAM interface
    output wire [23:0] mem_addr,
    output wire        mem_rd,
    output wire        mem_wr,
    input  wire [31:0] mem_rdata,
    input  wire        mem_done,
    output wire [7:0]  mem_wdata,

    // SPI slave host port (onboard_io)
    input  wire        spi_sck,
    input  wire        spi_mosi,
    output wire        spi_miso,
    input  wire        spi_cs_n,

    // SPI master flash port (spi_flash_master) — up to 4 NOR-flash chips
    input  wire        m_spi_miso,
    output wire        m_spi_mosi,
    output wire        m_spi_sclk,
    output wire        m_spi_cs0,
    output wire        m_spi_cs1,
    output wire        m_spi_cs2,
    output wire        m_spi_cs3,

    // Audio / cassette
    output wire        speaker_out,
    output wire        cassette_out,
    input  wire        cassette_in,

    // Pushbuttons
    input  wire        btn0,
    input  wire        btn1,
    input  wire        btn2,

    // Soft-switch visibility (consumed by external video generator and
    // clock-control logic)
    output wire        SW_80COL,
    output wire        SW_ALTCHARSET,
    output wire        SW_PAGE2,
    output wire        SW_MIXED,
    output wire        SW_AN0,
    output wire        SW_AN1,
    output wire        SW_AN2,
    output wire        SW_DHIRES,
    output wire        SW_SHR_EN,
    output wire        SW_SHR_MONO,
    output wire        SW_MONOCOLOR,
    output wire [7:0]  SW_TBCOLOR,
    output wire        SW_CPU_SPEED,
    output wire        SW_LC_PREWRITE,

    // Bus-headroom telemetry (feeds external clock-control logic that
    // drives cpu_clk when SW_CPU_SPEED is active; see
    // apple2_memory_design.md §5.5)
    output wire [7:0]  bus_slack_cycles,
    output wire        bus_overrun,
    input  wire        bus_overrun_clr
);

    // -------------------------------------------------------------------------
    // CPU bus-cycle pulse
    //
    // cpu_clk is a level signal from the CPU clock domain. Generate a single
    // clk-cycle pulse on its rising edge to drive the peripherals' cpu_phi.
    // -------------------------------------------------------------------------
    reg cpu_clk_d;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) cpu_clk_d <= 1'b0;
        else          cpu_clk_d <= cpu_clk;
    end
    wire cpu_phi_pulse = cpu_clk && !cpu_clk_d;

    // -------------------------------------------------------------------------
    // Inter-module wiring
    // -------------------------------------------------------------------------
    wire        cs_C0XX;
    wire [7:0]  mmu_cpu_dout;

    wire        softsw_bus_cs;
    wire [7:0]  softsw_cpu_dout;

    wire        onboard_bus_cs;
    wire [7:0]  onboard_cpu_dout;

    wire        spi_flash_bus_cs;
    wire [7:0]  spi_flash_cpu_dout;

    // Video <-> memory handshake (apple2_video drives data_req / v_blanking
    // / v_scan_line; apple2_memory drives video_data_out / valid / char_line
    // / SW_HIRES_out / SW_TEXT_out).
    wire        video_data_req;
    wire        v_blanking;
    wire [8:0]  v_scan_line;

    // CPU write strobe for the video snoop (single clk pulse when the CPU
    // bus cycle commits and rw=0 \u2014 derived from the existing cpu_phi_pulse).
    wire        cpu_write_stb = cpu_phi_pulse && !cpu_rw;

    // Soft-switch outputs consumed by the MMU
    wire        sw_80store;
    wire        sw_ramrd;
    wire        sw_ramwrt;
    wire        sw_intcxrom;
    wire        sw_altzp;
    wire        sw_intc3rom;
    wire        sw_page2;
    wire        sw_hires;
    wire        sw_text;
    wire        sw_mixed;
    wire        sw_bootrom;
    wire        sw_romwrt;
    wire [3:0]  sw_bank_sel_4;
    wire        sw_lcram;
    wire        sw_lcbnk2;
    wire        sw_lcwrt;
    wire [6:0]  sw_shadow;
    wire        sw_shr_en;

    // 4 → 8-bit BANK_SEL extension (MMU widened per apple2_memory_design §7.7;
    // softswitch currently exports 4 bits per its own §3 contract).
    wire [7:0]  sw_bank_sel_8 = {4'b0, sw_bank_sel_4};

    // -------------------------------------------------------------------------
    // CPU read-data mux
    //
    // Priority: spi_flash_master > onboard_io > softswitch > MMU. The
    // peripherals' bus_cs signals are designed to be mutually exclusive
    // (spi_flash_master decodes $C0F0..$C0F6; softswitch and onboard_io
    // decode disjoint subsets of $C0xx — see softswitch.v overlap notes
    // and onboard_io.v bus_cs decode). MMU drives the rest (SDRAM read
    // data, ROM, undecoded $C0xx → 0).
    // -------------------------------------------------------------------------
    wire [7:0]  io_rdata = spi_flash_bus_cs ? spi_flash_cpu_dout :
                           onboard_bus_cs   ? onboard_cpu_dout   :
                           softsw_bus_cs    ? softsw_cpu_dout    :
                                              8'h00;

    assign cpu_dout = mmu_cpu_dout;     // The MMU's CPU-read mux already
                                        // routes io_rdata when cs_C0XX is
                                        // asserted, so we only need to feed
                                        // io_rdata into the MMU.

    // -------------------------------------------------------------------------
    // apple2_memory (MMU + bus arbiter + video DMA + boot ROM)
    // -------------------------------------------------------------------------
    apple2_memory u_mmu (
        .clk              (clk),
        .reset_n          (reset_n),
        .cpu_clk          (cpu_clk),

        .cpu_addr         (cpu_addr),
        .cpu_din          (cpu_din),
        .cpu_dout         (mmu_cpu_dout),
        .cpu_rw           (cpu_rw),
        .mem_ready        (mem_ready),

        .video_data_req   (video_data_req),
        .v_blanking       (v_blanking),
        .v_scan_line      (v_scan_line),
        .video_data_out   (video_data_out),
        .video_data_valid (video_data_valid),
        .video_char_line  (video_char_line),
        .SW_HIRES_out     (SW_HIRES_out),
        .SW_TEXT_out      (SW_TEXT_out),

        .mem_addr         (mem_addr),
        .mem_rd           (mem_rd),
        .mem_wr           (mem_wr),
        .mem_rdata        (mem_rdata),
        .mem_done         (mem_done),
        .mem_wdata        (mem_wdata),

        .cs_C0XX          (cs_C0XX),
        .io_rdata         (io_rdata),

        .SW_80STORE       (sw_80store),
        .SW_RAMRD         (sw_ramrd),
        .SW_RAMWRT        (sw_ramwrt),
        .SW_INTCXROM      (sw_intcxrom),
        .SW_ALTZP         (sw_altzp),
        .SW_INTC3ROM      (sw_intc3rom),
        .SW_PAGE2         (sw_page2),
        .SW_HIRES         (sw_hires),
        .SW_TEXT          (sw_text),
        .SW_MIXED         (sw_mixed),
        .SW_BOOTROM       (sw_bootrom),
        .SW_ROMWRT        (sw_romwrt),
        .SW_SHADOW        (sw_shadow),
        .SW_BANK_SEL      (sw_bank_sel_8),
        .SW_LCRAM         (sw_lcram),
        .SW_LCBNK2        (sw_lcbnk2),
        .SW_LCWRT         (sw_lcwrt),
        .SW_SHR           (sw_shr_en),

        .bus_slack_cycles (bus_slack_cycles),
        .bus_overrun      (bus_overrun),
        .bus_overrun_clr  (bus_overrun_clr)
    );

    // -------------------------------------------------------------------------
    // softswitch
    // -------------------------------------------------------------------------
    softswitch u_softswitch (
        .clk              (clk),
        .reset_n          (reset_n),

        .cpu_addr         (cpu_addr[7:0]),
        .cpu_din          (cpu_din),
        .cpu_dout         (softsw_cpu_dout),
        .cpu_rw           (cpu_rw),
        .cpu_phi          (cpu_phi_pulse),

        .mem_dev_io       (cs_C0XX),
        .v_blanking       (v_blanking),
        .softsw_bus_cs    (softsw_bus_cs),

        .SW_80STORE       (sw_80store),
        .SW_RAMRD         (sw_ramrd),
        .SW_RAMWRT        (sw_ramwrt),
        .SW_INTCXROM      (sw_intcxrom),
        .SW_ALTZP         (sw_altzp),
        .SW_INTC3ROM      (sw_intc3rom),

        .SW_80COL         (SW_80COL),
        .SW_ALTCHARSET    (SW_ALTCHARSET),
        .SW_TEXT          (sw_text),
        .SW_MIXED         (sw_mixed),
        .SW_PAGE2         (sw_page2),
        .SW_HIRES         (sw_hires),
        .SW_AN0           (SW_AN0),
        .SW_AN1           (SW_AN1),
        .SW_AN2           (SW_AN2),
        .SW_DHIRES        (SW_DHIRES),

        .SW_SHR_EN        (sw_shr_en),
        .SW_SHR_MONO      (SW_SHR_MONO),
        .SW_MONOCOLOR     (SW_MONOCOLOR),
        .SW_TBCOLOR       (SW_TBCOLOR),

        .SW_BOOTROM       (sw_bootrom),
        .SW_ROMWRT        (sw_romwrt),
        .SW_CPU_SPEED     (SW_CPU_SPEED),

        .SW_BANK_SEL      (sw_bank_sel_4),

        .SW_LCRAM         (sw_lcram),
        .SW_LCBNK2        (sw_lcbnk2),
        .SW_LCWRT         (sw_lcwrt),
        .SW_LC_PREWRITE   (SW_LC_PREWRITE),

        .SW_SHADOW        (sw_shadow)
    );

    // Expose mixed/page2 to the world (already wired internally).
    // (sw_page2/sw_mixed are wires; we forward them.)
    assign SW_PAGE2 = sw_page2;
    assign SW_MIXED = sw_mixed;
    assign SW_SHR_EN = sw_shr_en;

    // -------------------------------------------------------------------------
    // onboard_io
    // -------------------------------------------------------------------------
    onboard_io u_onboard_io (
        .clk              (clk),
        .reset_n          (reset_n),

        .cpu_addr         (cpu_addr[7:0]),
        .cpu_din          (cpu_din),
        .cpu_dout         (onboard_cpu_dout),
        .cpu_rw           (cpu_rw),
        .cpu_phi          (cpu_phi_pulse),

        .cs_onboard_io    (cs_C0XX),
        .onboard_bus_cs   (onboard_bus_cs),

        .spi_sck          (spi_sck),
        .spi_mosi         (spi_mosi),
        .spi_miso         (spi_miso),
        .spi_cs_n         (spi_cs_n),

        .speaker_out      (speaker_out),
        .cassette_out     (cassette_out),
        .cassette_in      (cassette_in),

        .btn0             (btn0),
        .btn1             (btn1),
        .btn2             (btn2)
    );

    // -------------------------------------------------------------------------
    // spi_flash_master (SPI-master controller for up to 4 NOR-flash chips,
    //                   $C0F0..$C0F6 register window)
    // -------------------------------------------------------------------------
    spi_flash_master u_spi_flash_master (
        .clk              (clk),
        .reset_n          (reset_n),

        .cpu_addr         (cpu_addr[7:0]),
        .cpu_din          (cpu_din),
        .cpu_dout         (spi_flash_cpu_dout),
        .cpu_rw           (cpu_rw),
        .cpu_phi          (cpu_phi_pulse),

        .cs_spi_flash     (cs_C0XX),
        .spi_flash_bus_cs (spi_flash_bus_cs),

        .m_spi_miso       (m_spi_miso),
        .m_spi_mosi       (m_spi_mosi),
        .m_spi_sclk       (m_spi_sclk),
        .m_spi_cs0        (m_spi_cs0),
        .m_spi_cs1        (m_spi_cs1),
        .m_spi_cs2        (m_spi_cs2),
        .m_spi_cs3        (m_spi_cs3)
    );

    // -------------------------------------------------------------------------
    // apple2_video (VGA generator, char ROM, SHR SCB/palette snoop)
    // -------------------------------------------------------------------------
    apple2_video u_video (
        .clk              (clk),
        .reset_n          (reset_n),

        // CPU bus snoop
        .cpu_addr         (cpu_addr),
        .cpu_din          (cpu_din),
        .cpu_rw           (cpu_rw),
        .cpu_write_stb    (cpu_write_stb),

        // Pixel FIFO from memory controller
        .video_data_in    (video_data_out),
        .video_data_valid (video_data_valid),
        .video_data_req   (video_data_req),
        .v_scan_line      (v_scan_line),
        .v_blanking       (v_blanking),

        // Tags from memory controller
        .SW_HIRES_in      (SW_HIRES_out),
        .SW_TEXT_in       (SW_TEXT_out),
        .video_char_line  (video_char_line),

        // Soft switches
        .SW_80COL         (SW_80COL),
        .SW_80VID         (SW_80COL),     // 80VID and 80COL share value here
        .SW_ALTCHAR       (SW_ALTCHARSET),
        .SW_PAGE2         (sw_page2),
        .SW_MIXED         (sw_mixed),
        .SW_AN3           (SW_DHIRES),
        .SW_SHR_EN        (sw_shr_en),
        .SW_SHR_MONO      (SW_SHR_MONO),
        .SW_MONOCOLOR     (SW_MONOCOLOR),
        .SW_TBCOLOR       (SW_TBCOLOR),

        // Interrupts
        .irq_vbl          (irq_vbl),
        .irq_scanline     (irq_scanline),

        // VGA pads
        .vga_r            (vga_r),
        .vga_g            (vga_g),
        .vga_b            (vga_b),
        .vga_hsync        (vga_hsync),
        .vga_vsync        (vga_vsync),
        .vga_de           (vga_de),

        // Verification / monitoring
        .vc_out           (vc)
    );

endmodule
