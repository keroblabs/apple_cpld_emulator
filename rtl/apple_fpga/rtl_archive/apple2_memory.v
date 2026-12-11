// -----------------------------------------------------------------------------
// apple2_memory
//
// Top-level Apple II / IIGS memory controller wrapper.  Implements
// apple2_memory_design.md by composing the sub-modules under rtl/mmu/
// plus the on-chip bootrom (rtl/bootrom.v).
//
// External port contract: docs/docs_design/apple2_memory_design.md §3.
// (`cs_rom` and `rom_rdata` are no longer top-level ports — the bootrom
// is instantiated internally; see §18.)
//
// Departures from the archive baseline:
//   - A0<->A16 shuffle (§6) is applied at the SDRAM boundary so a single
//     32-bit read returns { MAIN[n+1], AUX[n+1], MAIN[n], AUX[n] }.
//   - BANK_SEL widened to 8 bits (§7.7).
//   - SHADOW bit 6 (I/O remap) intentionally NOT implemented (§7.9).
//   - Bootrom is internal (§18).
//   - Legacy video fetch is 40 SDRAM reads per Apple line (one 32-bit
//     read carries one MAIN/AUX dot-octet pair).
//   - SCB / palette fetches are handled by the video generator via CPU
//     write snooping; this block fetches pixel data only (§9.5).
// -----------------------------------------------------------------------------
module apple2_memory (
    input  wire        clk,                 // 100.7 MHz system clock
    input  wire        reset_n,             // active-low synchronous deassert
    input  wire        cpu_clk,             // CPU bus phase (level, not a clock)

    // CPU bus
    input  wire [23:0] cpu_addr,
    input  wire [7:0]  cpu_din,
    output wire [7:0]  cpu_dout,
    input  wire        cpu_rw,
    output wire        mem_ready,

    // Video control / data
    input  wire        video_data_req,
    input  wire        v_blanking,
    input  wire [8:0]  v_scan_line,
    output wire [31:0] video_data_out,
    output wire        video_data_valid,
    output wire [2:0]  video_char_line,
    output wire        SW_HIRES_out,
    output wire        SW_TEXT_out,

    // SDRAM
    output wire [23:0] mem_addr,
    output wire        mem_rd,
    output wire        mem_wr,
    input  wire [31:0] mem_rdata,
    input  wire        mem_done,
    output wire [7:0]  mem_wdata,

    // I/O page
    output wire        cs_C0XX,
    input  wire [7:0]  io_rdata,

    // Soft switches
    input  wire        SW_80STORE,
    input  wire        SW_RAMRD,
    input  wire        SW_RAMWRT,
    input  wire        SW_INTCXROM,
    input  wire        SW_ALTZP,
    input  wire        SW_INTC3ROM,
    input  wire        SW_PAGE2,
    input  wire        SW_HIRES,
    input  wire        SW_TEXT,
    input  wire        SW_MIXED,
    input  wire        SW_BOOTROM,
    input  wire        SW_ROMWRT,
    input  wire [6:0]  SW_SHADOW,
    input  wire [7:0]  SW_BANK_SEL,
    input  wire        SW_LCRAM,
    input  wire        SW_LCBNK2,
    input  wire        SW_LCWRT,
    input  wire        SW_SHR,             // 1 = IIGS Super Hi-Res active

    // Bus-headroom telemetry (from mmu_arbiter, forwarded to top)
    output wire [7:0]  bus_slack_cycles,
    output wire        bus_overrun,
    input  wire        bus_overrun_clr
);

    // -------------------------------------------------------------------------
    // cpu_clk edge detection (used as CPU-slot start qualifier).  The arbiter
    // owns the real bus-ownership FSM; the qualifier here just gates state
    // updates that must happen exactly once per CPU bus cycle.
    // -------------------------------------------------------------------------
    reg cpu_clk_d;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) cpu_clk_d <= 1'b0;
        else          cpu_clk_d <= cpu_clk;
    end
    wire cpu_access = cpu_clk && !cpu_clk_d;

    // -------------------------------------------------------------------------
    // Mixed-mode override (§8.4).  IIe text band overrides HIRES/TEXT.
    // -------------------------------------------------------------------------
    wire in_mixed_text_band = (v_scan_line >= 9'd320);
    wire mixed_text = SW_MIXED && in_mixed_text_band;
    assign SW_HIRES_out = SW_HIRES && !mixed_text;
    assign SW_TEXT_out  = SW_TEXT  ||  mixed_text;

    // -------------------------------------------------------------------------
    // mmu_cpu_xlate — logical->physical translation
    // -------------------------------------------------------------------------
    wire [23:0] cpu_phys_addr;
    wire        cpu_aux_sel;       // (diag, unused at top)
    wire        cs_rom;
    wire        cs_C0XX_int;
    wire        write_inhibit;

    mmu_cpu_xlate u_xlate (
        .clk           (clk),
        .reset_n       (reset_n),
        .cpu_addr      (cpu_addr),
        .cpu_rw        (cpu_rw),
        .cpu_access    (cpu_access),
        .SW_80STORE    (SW_80STORE),
        .SW_RAMRD      (SW_RAMRD),
        .SW_RAMWRT     (SW_RAMWRT),
        .SW_INTCXROM   (SW_INTCXROM),
        .SW_ALTZP      (SW_ALTZP),
        .SW_INTC3ROM   (SW_INTC3ROM),
        .SW_PAGE2      (SW_PAGE2),
        .SW_HIRES      (SW_HIRES),
        .SW_BOOTROM    (SW_BOOTROM),
        .SW_ROMWRT     (SW_ROMWRT),
        .SW_LCRAM      (SW_LCRAM),
        .SW_LCBNK2     (SW_LCBNK2),
        .SW_LCWRT      (SW_LCWRT),
        .SW_BANK_SEL   (SW_BANK_SEL),
        .cpu_phys_addr (cpu_phys_addr),
        .aux_sel       (cpu_aux_sel),
        .cs_rom        (cs_rom),
        .cs_C0XX       (cs_C0XX_int),
        .write_inhibit (write_inhibit)
    );
    assign cs_C0XX = cs_C0XX_int;

    // -------------------------------------------------------------------------
    // Legacy video address generator (§8)
    // -------------------------------------------------------------------------
    wire [23:0] legacy_video_logical;
    wire [2:0]  video_char_line_legacy;

    // fetch_advance pulse: a video fetch from this generator was granted.
    wire video_grant_w;
    wire video_fetch_advance_legacy;
    wire video_fetch_advance_shr;

    mmu_video_addr u_vaddr (
        .clk                (clk),
        .reset_n            (reset_n),
        .v_scan_line        (v_scan_line),
        .SW_PAGE2           (SW_PAGE2),
        .SW_HIRES_eff       (SW_HIRES_out),
        .SW_TEXT_eff        (SW_TEXT_out),
        .fetch_advance      (video_fetch_advance_legacy),
        .video_logical_addr (legacy_video_logical),
        .video_char_line    (video_char_line_legacy)
    );
    assign video_char_line = video_char_line_legacy;

    // -------------------------------------------------------------------------
    // SHR sequencer (§9)
    // -------------------------------------------------------------------------
    wire [23:0] shr_logical_addr;
    wire        shr_line_active;

    // SHADOW evaluation for SHR buffer ($2000-$9FFF) (§7.5.1 bit 3).
    // SHADOW bit = 0 -> shadow active (DMA from $00/$01); = 1 -> from $E0/$E1.
    wire shr_shadow_active = !SW_SHADOW[3];

    mmu_shr_sequencer u_shr (
        .clk              (clk),
        .reset_n          (reset_n),
        .v_scan_line      (v_scan_line),
        .shadow_active    (shr_shadow_active),
        .fetch_advance    (video_fetch_advance_shr),
        .shr_logical_addr (shr_logical_addr),
        .shr_line_active  (shr_line_active)
    );

    // -------------------------------------------------------------------------
    // Video logical address mux + SHADOW redirection for legacy modes
    // (§7.5.1).  Inputs: logical address from the selected generator.
    // Output: redirected address before shuffle.
    //
    // For legacy modes the address is in bank $00 by construction; we may
    // need to lift it to $E0/$E1 if shadow is disabled for that region.
    // For aux-side bytes the natural bank is $01/$E1 — this design feeds
    // a single MAIN logical address into the shuffle, and the shuffle
    // packs MAIN+AUX into one SDRAM word, so bank steering acts only on
    // the high byte.
    // -------------------------------------------------------------------------
    wire [15:0] legacy_off = legacy_video_logical[15:0];

    // Region decode in bank 0 (per §7.5.1).
    wire in_text   = (legacy_off >= 16'h0400) && (legacy_off <= 16'h07FF);
    wire in_hires1 = (legacy_off >= 16'h2000) && (legacy_off <= 16'h3FFF);
    wire in_hires2 = (legacy_off >= 16'h4000) && (legacy_off <= 16'h5FFF);

    wire legacy_shadow_active =
         (in_text   && !SW_SHADOW[0]) |
         (in_hires1 && !SW_SHADOW[1]) |
         (in_hires2 && !SW_SHADOW[2]);

    // When shadow is disabled for this region, redirect to $E0.  The
    // shuffle (§6) only fires for banks $00/$01; reads from $E0/$E1
    // bypass the shuffle (intentional — see §11).
    wire [7:0]  legacy_bank = legacy_shadow_active ? 8'h00 : 8'hE0;
    wire [23:0] legacy_video_phys = {legacy_bank, legacy_off};

    // SHR sequencer already chooses $01 vs $E1 based on shadow_active.
    wire [23:0] video_logical = SW_SHR ? shr_logical_addr : legacy_video_phys;

    // -------------------------------------------------------------------------
    // Shuffle (§6) — applied uniformly at SDRAM boundary.
    //
    // CPU path: $00/$01 always shuffled; $E0/$E1 shuffled only in legacy
    //           mode (disable_e0e1 = SW_SHR).
    // Video path: in legacy mode the shuffle applies (MAIN/AUX interleave);
    //             in SHR mode the shuffle is bypassed entirely because SHR
    //             pixel data is linear within a single bank.
    // -------------------------------------------------------------------------
    wire [23:0] cpu_phys_addr_shuf;
    wire [23:0] video_addr_shuf_raw;

    mmu_addr_shuffle u_shuf_cpu (
        .in_addr       (cpu_phys_addr),
        .disable_e0e1  (SW_SHR),
        .out_addr      (cpu_phys_addr_shuf)
    );
    mmu_addr_shuffle u_shuf_vid (
        .in_addr       (video_logical),
        .disable_e0e1  (SW_SHR),
        .out_addr      (video_addr_shuf_raw)
    );

    // SHR bypasses the video shuffle entirely — SHR addresses ($E1 or
    // $01) are already linear.  Legacy modes need the shuffle to pack
    // MAIN+AUX into one 32-bit word.
    wire [23:0] video_addr_shuf = SW_SHR ? video_logical : video_addr_shuf_raw;

    // -------------------------------------------------------------------------
    // CPU cache (§10)
    // -------------------------------------------------------------------------
    wire [7:0] cache_byte;
    wire       cache_hit;
    wire       mem_rdata_valid_cpu;
    wire       mem_rdata_valid_video;

    // The CPU SDRAM write pulse for cache invalidation (driven by arbiter)
    wire cpu_wr_pulse;

    mmu_cpu_cache u_cache (
        .clk                 (clk),
        .reset_n             (reset_n),
        .cpu_phys_addr       (cpu_phys_addr_shuf),
        .cpu_rw              (cpu_rw),
        .cpu_access          (cpu_access),
        .cpu_wr_pulse        (cpu_wr_pulse),
        .mem_rdata           (mem_rdata),
        .mem_rdata_valid_cpu (mem_rdata_valid_cpu),
        .SW_RAMRD            (SW_RAMRD),
        .SW_RAMWRT           (SW_RAMWRT),
        .SW_ALTZP            (SW_ALTZP),
        .SW_80STORE          (SW_80STORE),
        .SW_PAGE2            (SW_PAGE2),
        .SW_INTCXROM         (SW_INTCXROM),
        .SW_INTC3ROM         (SW_INTC3ROM),
        .SW_LCRAM            (SW_LCRAM),
        .SW_LCBNK2           (SW_LCBNK2),
        .SW_BANK_SEL         (SW_BANK_SEL),
        .SW_BOOTROM          (SW_BOOTROM),
        .SW_SHR              (SW_SHR),
        .cache_byte          (cache_byte),
        .cache_hit           (cache_hit)
    );

    // -------------------------------------------------------------------------
    // Internal bootrom (§18)
    // -------------------------------------------------------------------------
    wire [7:0] rom_rdata;
    bootrom u_bootrom (
        .clock   (clk),
        .address (cpu_addr[7:0]),
        .rden    (cs_rom & cpu_rw),
        .q       (rom_rdata)
    );

    // -------------------------------------------------------------------------
    // CPU bus owner: SDRAM read/write request signals (post translation +
    // ROM/I/O suppression).
    // -------------------------------------------------------------------------
    wire cpu_targets_sdram = !cs_rom & !cs_C0XX_int;
    wire cpu_rd_req = cpu_access &  cpu_rw & cpu_targets_sdram & !cache_hit;
    wire cpu_wr_req = cpu_access & !cpu_rw & cpu_targets_sdram & !write_inhibit;

    // -------------------------------------------------------------------------
    // Video request: a fetch is pending if the FIFO wants more bytes and
    // the address generator has not yet finished its line.
    // -------------------------------------------------------------------------
    wire video_req = video_data_req &
                     (SW_SHR ? shr_line_active : 1'b1) &
                     !v_blanking;

    // -------------------------------------------------------------------------
    // Arbiter
    // -------------------------------------------------------------------------
    wire [23:0] arb_mem_addr;
    wire        arb_mem_rd;
    wire        arb_mem_wr;
    wire        arb_video_grant;
    wire        arb_cpu_grant;
    wire        arb_cpu_busy;
    wire        dma_idle;

    mmu_arbiter u_arb (
        .clk                  (clk),
        .reset_n              (reset_n),
        .cpu_clk              (cpu_clk),
        .cpu_rd_req           (cpu_rd_req),
        .cpu_wr_req           (cpu_wr_req),
        .cpu_phys_addr_shuf   (cpu_phys_addr_shuf),
        .video_req            (video_req),
        .video_addr_shuf      (video_addr_shuf),
        .v_blanking           (v_blanking),
        .mem_addr             (arb_mem_addr),
        .mem_rd               (arb_mem_rd),
        .mem_wr               (arb_mem_wr),
        .mem_rdata            (mem_rdata),
        .mem_done             (mem_done),
        .mem_rdata_valid_cpu  (mem_rdata_valid_cpu),
        .mem_rdata_valid_video(mem_rdata_valid_video),
        .video_grant          (arb_video_grant),
        .cpu_grant            (arb_cpu_grant),
        .cpu_busy             (arb_cpu_busy),
        .dma_idle             (dma_idle),
        .bus_slack_cycles     (bus_slack_cycles),
        .bus_overrun          (bus_overrun),
        .bus_overrun_clr      (bus_overrun_clr)
    );

    assign video_grant_w               = arb_video_grant;
    assign mem_addr                    = arb_mem_addr;
    assign mem_rd                      = arb_mem_rd;
    assign mem_wr                      = arb_mem_wr;
    assign mem_wdata                   = cpu_din;
    assign cpu_wr_pulse                = arb_mem_wr;

    // fetch_advance pulses go back to whichever generator owns the slot.
    assign video_fetch_advance_legacy = arb_video_grant & !SW_SHR;
    assign video_fetch_advance_shr    = arb_video_grant &  SW_SHR;

    // -------------------------------------------------------------------------
    // Video data output: pass-through from SDRAM tagged as video.
    // For legacy banks $00/$01 the shuffle already arranges the four
    // bytes as { MAIN[n+1], AUX[n+1], MAIN[n], AUX[n] }.  For SHR the
    // returned word is four consecutive pixel bytes.
    // -------------------------------------------------------------------------
    reg [31:0] vdata_r;
    reg        vvalid_r;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            vdata_r  <= 32'h0;
            vvalid_r <= 1'b0;
        end else begin
            vvalid_r <= 1'b0;
            if (mem_rdata_valid_video) begin
                vdata_r  <= mem_rdata;
                vvalid_r <= 1'b1;
            end
        end
    end
    assign video_data_out   = vdata_r;
    assign video_data_valid = vvalid_r;

    // -------------------------------------------------------------------------
    // CPU read data mux (§7.8)
    // -------------------------------------------------------------------------
    reg [7:0] cpu_dout_r;
    always @(*) begin
        if (cs_rom)            cpu_dout_r = rom_rdata;
        else if (cs_C0XX_int)  cpu_dout_r = io_rdata;
        else                   cpu_dout_r = cache_byte;
    end
    assign cpu_dout = cpu_dout_r;

    // -------------------------------------------------------------------------
    // mem_ready: low while any CPU SDRAM transaction is outstanding
    // (cache miss in flight OR pending write acknowledgement).  I/O and
    // cache-hit reads never de-assert.  The arbiter owns the busy state
    // for both reads and writes via cpu_busy; we just invert it here.
    // -------------------------------------------------------------------------
    assign mem_ready = !arb_cpu_busy;

    // -------------------------------------------------------------------------
    // unused-signal silencers (kept for symmetry / future debug)
    // -------------------------------------------------------------------------
    /* verilator lint_off UNUSEDSIGNAL */
    wire _unused = cpu_aux_sel | video_grant_w | arb_cpu_grant | dma_idle
                 | SW_SHADOW[6] | SW_SHADOW[5] | SW_SHADOW[4]
                 | (|legacy_video_logical[23:16]);
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
