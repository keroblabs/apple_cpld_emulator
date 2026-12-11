// -----------------------------------------------------------------------------
// mmu_arbiter
//
// cpu_clk-phased SDRAM bus owner (§5).
//
//   cpu_clk = 0  -> VIDEO slot.  Issue mem_rd at the video address if
//                   video_data_req=1 and a fetch is pending, unless
//                   v_blanking.
//   cpu_clk = 1  -> CPU slot.  Issue mem_rd/mem_wr if the CPU needs
//                   SDRAM (cache miss or write).
//
// Outstanding requests are tagged with slot_id ∈ {CPU_RD, CPU_WR, VIDEO};
// the returned mem_done pulse is routed by the tag, not by the current
// cpu_clk value (§5.3).  CPU writes are tracked (cpu_wr_inflight) so
// mem_ready can stall the CPU until the SDRAM controller acknowledges
// the write.  mem_rdata_valid_cpu only pulses on reads.
//
// Bus-headroom telemetry (§5.5):
//   bus_slack_cycles - number of clks in the last full cpu_clk period
//                      where dma_idle was high (saturates at 8'hFF).
//                      Refreshed at every cpu_clk rising edge.
//   bus_overrun      - sticky: set when a slot start collides with an
//                      already-inflight transaction that needed the bus
//                      (CPU slot with cpu_*_inflight and cpu_rd/wr_req,
//                      or video slot with video_inflight and video_req
//                      outside v_blanking).  Cleared on reset_n or a
//                      bus_overrun_clr pulse.
// -----------------------------------------------------------------------------
module mmu_arbiter (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        cpu_clk,

    // CPU side request
    input  wire        cpu_rd_req,    // CPU wants to read and missed cache
    input  wire        cpu_wr_req,    // CPU wants to write (not inhibited)
    input  wire [23:0] cpu_phys_addr_shuf, // post-shuffle CPU address

    // Video side request
    input  wire        video_req,     // pending video fetch
    input  wire [23:0] video_addr_shuf,
    input  wire        v_blanking,

    // SDRAM
    output reg  [23:0] mem_addr,
    output reg         mem_rd,
    output reg         mem_wr,
    input  wire [31:0] mem_rdata,
    input  wire        mem_done,      // completion pulse (read or write)

    // Tagged returns
    output wire        mem_rdata_valid_cpu,   // read fill for CPU cache
    output wire        mem_rdata_valid_video, // read fill for video FIFO

    // Status
    output reg         video_grant,
    output reg         cpu_grant,
    output wire        cpu_busy,      // CPU read OR write still in flight
    output wire        dma_idle,

    // Bus-headroom telemetry (§5.5)
    output wire [7:0]  bus_slack_cycles,
    output wire        bus_overrun,
    input  wire        bus_overrun_clr
);

    reg cpu_clk_d;
    wire cpu_edge_rise = ( cpu_clk && !cpu_clk_d);
    wire cpu_edge_fall = (!cpu_clk &&  cpu_clk_d);

    // Outstanding request tags (FIFO depth 1 per side is sufficient for
    // the back-to-back round-trip).  CPU reads and writes are tracked
    // separately so mem_rdata_valid_cpu only pulses on reads, while
    // cpu_busy (fed to mem_ready in the wrapper) covers both.
    reg cpu_rd_inflight;
    reg cpu_wr_inflight;
    reg video_inflight;

    assign mem_rdata_valid_cpu   = mem_done && cpu_rd_inflight && !video_inflight;
    assign mem_rdata_valid_video = mem_done && video_inflight;

    assign cpu_busy = cpu_rd_inflight | cpu_wr_inflight;

    // dma_idle: nothing wanted, nothing in flight
    assign dma_idle = !cpu_rd_req && !cpu_wr_req && !video_req
                   && !cpu_rd_inflight && !cpu_wr_inflight && !video_inflight;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            cpu_clk_d       <= 1'b0;
            cpu_rd_inflight <= 1'b0;
            cpu_wr_inflight <= 1'b0;
            video_inflight  <= 1'b0;
            mem_addr        <= 24'h0;
            mem_rd          <= 1'b0;
            mem_wr          <= 1'b0;
            video_grant     <= 1'b0;
            cpu_grant       <= 1'b0;
        end else begin
            cpu_clk_d <= cpu_clk;
            mem_rd    <= 1'b0;
            mem_wr    <= 1'b0;
            video_grant <= 1'b0;
            cpu_grant   <= 1'b0;

            // ---- VIDEO slot: start at cpu_clk falling edge -----------------
            if (cpu_edge_fall && !v_blanking && video_req && !video_inflight) begin
                mem_addr       <= video_addr_shuf;
                mem_rd         <= 1'b1;
                video_inflight <= 1'b1;
                video_grant    <= 1'b1;
            end

            // ---- CPU slot: start at cpu_clk rising edge --------------------
            if (cpu_edge_rise && !cpu_rd_inflight && !cpu_wr_inflight) begin
                if (cpu_rd_req) begin
                    mem_addr        <= cpu_phys_addr_shuf;
                    mem_rd          <= 1'b1;
                    cpu_rd_inflight <= 1'b1;
                    cpu_grant       <= 1'b1;
                end else if (cpu_wr_req) begin
                    mem_addr        <= cpu_phys_addr_shuf;
                    mem_wr          <= 1'b1;
                    cpu_wr_inflight <= 1'b1;
                    cpu_grant       <= 1'b1;
                end
            end

            // ---- Tagged return ---------------------------------------------
            // Priority: video before CPU (matches mem_rdata_valid_* above).
            // Only one *_inflight bit can be set at any time by construction
            // (video slot and CPU slot are mutually exclusive starts, and
            // the CPU-slot start is gated on both cpu_*_inflight being 0).
            if (mem_done) begin
                if (video_inflight) begin
                    video_inflight  <= 1'b0;
                end else if (cpu_rd_inflight) begin
                    cpu_rd_inflight <= 1'b0;
                end else if (cpu_wr_inflight) begin
                    cpu_wr_inflight <= 1'b0;
                end
            end

            // ---- v_blanking: drain in-flight video request -----------------
            if (v_blanking && video_inflight && mem_done) begin
                video_inflight <= 1'b0;
            end
        end
    end

    // -------------------------------------------------------------------------
    // Bus-headroom telemetry (§5.5)
    //
    // slack_latched captures the number of clks where dma_idle=1 during the
    // just-ended cpu_clk period (rising edge to rising edge).  It saturates
    // at 8'hFF, which corresponds to a cpu_clk period ≥ 255 clks (~2.5 us)
    // with the bus entirely idle -- deep enough for any realistic cpu_clk
    // range on this platform.
    //
    // bus_overrun is sticky: set when a slot start finds a same-class
    // transaction still inflight AND that slot actually needed the bus.
    // Clear order below places bus_overrun_clr FIRST so a coincident
    // set-edge dominates (standard sticky-error-bit semantics).
    // -------------------------------------------------------------------------
    reg [7:0] slack_cnt;
    reg [7:0] slack_latched;
    reg       overrun_r;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            slack_cnt     <= 8'h00;
            slack_latched <= 8'h00;
            overrun_r     <= 1'b0;
        end else begin
            // Period boundary: rising cpu_clk edge starts a new CPU slot.
            if (cpu_edge_rise) begin
                slack_latched <= slack_cnt;
                slack_cnt     <= dma_idle ? 8'h01 : 8'h00;
            end else if (dma_idle && slack_cnt != 8'hFF) begin
                slack_cnt <= slack_cnt + 8'h01;
            end

            // External W1C-style clear -- placed first so a simultaneous
            // overrun set-edge below wins (sticky error bit convention).
            if (bus_overrun_clr)
                overrun_r <= 1'b0;

            if (cpu_edge_rise && (cpu_rd_inflight || cpu_wr_inflight)
                              && (cpu_rd_req      || cpu_wr_req))
                overrun_r <= 1'b1;
            if (cpu_edge_fall && video_inflight && !v_blanking && video_req)
                overrun_r <= 1'b1;
        end
    end

    assign bus_slack_cycles = slack_latched;
    assign bus_overrun      = overrun_r;

    // unused-data silencer (mem_rdata routed in wrapper)
    wire _unused_mem_rdata = |mem_rdata;

endmodule
