// -----------------------------------------------------------------------------
// io_disk_ii — Disk II Interface Card RTL block (slot 6, $C0E0-$C0EF)
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md §16
// Architecture reference: docs/docs_architecture/apple2-disk-ii-reference.md
//
// This block is a thin bridge between the standard Disk II soft switches and
// two SPI-slave registers (0x10 disk-status RO, 0x11 disk-data R/W). It does
// NOT perform GCR encode/decode or sector framing — that is the SPI master's
// responsibility.
//
// Inputs/outputs are designed to plug into onboard_io.v at the same level as
// the existing keyboard / paddle / comm-channel logic.
// -----------------------------------------------------------------------------

module io_disk_ii (
    input  wire        clk,
    input  wire        reset_n,

    // CPU bus (filtered to this block's address range by the parent)
    input  wire [7:0]  cpu_addr,
    input  wire [7:0]  cpu_din,
    output reg  [7:0]  cpu_dout,
    input  wire        cpu_rw,
    input  wire        cpu_phi,
    input  wire        cs_onboard_io,   // $C0xx qualifier from MMU
    output wire        disk_bus_cs,     // this block owns the CPU read bus this cycle

    // SPI-slave register interface (from io top-level)
    input  wire        spi_frame_valid,
    input  wire [4:0]  spi_addr,
    /* verilator lint_off UNUSEDSIGNAL */
    input  wire [10:0] spi_data,
    /* verilator lint_on UNUSEDSIGNAL */

    // Outputs back to the top-level for the SPI readback mux
    output reg  [10:0] disk_status,     // {tx_pend, rx_cons, wr_mode, drive_sel, motor, track[5:0]}
    output reg  [7:0]  disk_tx_data     // CPU-written byte for the master to fetch
);

//////////////////////////////////////////////////////////////////////////////////////
// Address decode — $C0E0..$C0EF
//////////////////////////////////////////////////////////////////////////////////////

wire addr_disk = cs_onboard_io && (cpu_addr[7:4] == 4'hE);

wire is_step  = addr_disk && (cpu_addr[3]    == 1'b0);                       // $C0E0..$C0E7
wire is_motor = addr_disk && (cpu_addr[3:1]  == 3'b100);                     // $C0E8/$C0E9
wire is_drive = addr_disk && (cpu_addr[3:1]  == 3'b101);                     // $C0EA/$C0EB
wire is_q6l   = addr_disk && (cpu_addr[3:0]  == 4'hC);                       // $C0EC (data shifter)
wire is_q6h   = addr_disk && (cpu_addr[3:0]  == 4'hD);                       // $C0ED (write latch / status)
wire is_q7l   = addr_disk && (cpu_addr[3:0]  == 4'hE);                       // $C0EE (read mode)
wire is_q7h   = addr_disk && (cpu_addr[3:0]  == 4'hF);                       // $C0EF (write mode)

assign disk_bus_cs = addr_disk && cpu_rw;

//////////////////////////////////////////////////////////////////////////////////////
// Internal state
//////////////////////////////////////////////////////////////////////////////////////

reg [3:0]  step_phase;        // bitmask of magnets currently energized
reg [6:0]  curr_phase;        // half-track position (0..79)
reg        motor_on;
reg        drive_sel;         // 0 = drive 1, 1 = drive 2
reg        write_mode;        // 0 = read, 1 = write
reg [7:0]  disk_rx_data;      // byte the SPI master delivered to the CPU
reg        cpu_tx_pending;    // CPU has data the master hasn't fetched
reg        cpu_rx_consumed;   // CPU consumed the byte; master must refill

wire [5:0] curr_track = curr_phase[6:1];

//////////////////////////////////////////////////////////////////////////////////////
// Stepper / motor / drive / mode latches
//////////////////////////////////////////////////////////////////////////////////////

wire [1:0] step_phase_idx = cpu_addr[2:1];          // 0..3
wire       step_on        = cpu_addr[0];            // 1 = energize, 0 = de-energize

// Combinational next-step calculation. Direction is +1 / -1 / 0.
reg signed [1:0] step_dir;
reg  [3:0] step_phase_next;
always @(*) begin
    step_phase_next = step_phase;
    if (cpu_phi && is_step) begin
        if (step_on) step_phase_next = step_phase |  (4'b0001 << step_phase_idx);
        else         step_phase_next = step_phase & ~(4'b0001 << step_phase_idx);
    end

    step_dir = 2'sd0;
    // Move only when the magnet opposite the cog is OFF and exactly one
    // adjacent magnet is on.
    if ((step_phase_next & (4'b0001 << curr_phase[1:0])) == 4'b0) begin
        if (|(step_phase_next & (4'b0001 << ((curr_phase[1:0] + 2'd1) & 2'd3))))
            step_dir = 2'sd1;
        else if (|(step_phase_next & (4'b0001 << ((curr_phase[1:0] + 2'd3) & 2'd3))))
            step_dir = -2'sd1;
    end
end

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        step_phase      <= 4'b0;
        curr_phase      <= 7'd0;
        motor_on        <= 1'b0;
        drive_sel       <= 1'b0;
        write_mode      <= 1'b0;
        disk_rx_data    <= 8'b0;
        disk_tx_data    <= 8'b0;
        cpu_tx_pending  <= 1'b0;
        cpu_rx_consumed <= 1'b1;  // force master to load first byte
    end else begin
        // ---- CPU-side latches (one cpu_phi per bus cycle) ----
        if (cpu_phi && is_step) begin
            step_phase <= step_phase_next;
            // Apply movement (saturating to 0..79). step_dir is -1, 0, or +1.
            if (step_dir == 2'sd1) begin
                if (curr_phase < 7'd79) curr_phase <= curr_phase + 7'd1;
            end else if (step_dir == -2'sd1) begin
                if (curr_phase != 7'd0) curr_phase <= curr_phase - 7'd1;
            end
        end

        if (cpu_phi && is_motor) motor_on   <= cpu_addr[0];
        if (cpu_phi && is_drive) drive_sel  <= cpu_addr[0];
        if (cpu_phi && is_q7l)   write_mode <= 1'b0;
        if (cpu_phi && is_q7h)   write_mode <= 1'b1;

        // ---- Data path: rx_consumed (CPU read $C0EC) ----
        // CPU set ... SPI clear (SPI wins, like comm RX). Order NBAs so SPI is last.
        if (cpu_phi && is_q6l && cpu_rw) cpu_rx_consumed <= 1'b1;

        // SPI write to 0x11: deliver byte, clear consumed
        if (spi_frame_valid && spi_addr == 5'h11) begin
            disk_rx_data    <= spi_data[7:0];
            cpu_rx_consumed <= 1'b0;
        end

        // ---- Data path: tx_pending (CPU wrote to disk) ----
        // SPI clear ... CPU set (CPU wins, like comm TX). Order NBAs so CPU is last.
        if (spi_frame_valid && spi_addr == 5'h11) begin
            // SPI read of 0x11: master is fetching the CPU-written byte
            // (the SPI master read uses the readback mechanism; the master
            // ALWAYS reads the response of the *previous* frame, so any frame
            // addressed to 0x11 — read OR write — consumes the pending byte.
            // However a 0x11 write also delivers data; that's handled above
            // and is independent of the pending flag.)
            cpu_tx_pending <= 1'b0;
        end

        // CPU write to $C0ED (Q6H): always latches data; sets pending only
        // when in write mode.
        if (cpu_phi && is_q6h && !cpu_rw) begin
            disk_tx_data <= cpu_din;
            if (write_mode) cpu_tx_pending <= 1'b1;
        end

        // CPU write to $C0EC (Q6L) in write mode: latch and set pending
        // (mirrors DiskReadWrite in the reference C model).
        if (cpu_phi && is_q6l && !cpu_rw && write_mode) begin
            disk_tx_data   <= cpu_din;
            cpu_tx_pending <= 1'b1;
        end
    end
end

//////////////////////////////////////////////////////////////////////////////////////
// Status register snapshot — combinational, sampled into SPI readback at the
// top-level on spi_frame_valid.
//////////////////////////////////////////////////////////////////////////////////////

always @(*) begin
    disk_status = {cpu_tx_pending, cpu_rx_consumed, write_mode,
                   drive_sel, motor_on, curr_track};
end

//////////////////////////////////////////////////////////////////////////////////////
// CPU read MUX
//////////////////////////////////////////////////////////////////////////////////////

always @(*) begin
    cpu_dout = 8'h00;
    if (addr_disk && cpu_rw) begin
        if (is_q6l)      cpu_dout = disk_rx_data;
        else if (is_q6h) cpu_dout = 8'h00;          // write-protect bit reserved 0
        // is_q7l / is_q7h / stepper / motor / drive reads return 0
    end
end

endmodule
