// -----------------------------------------------------------------------------
// spi_flash_regs — Register file + CPU-side SRAM access + CPU read MUX
// for spi_flash_master.
//
// Owns: taddr[11:0], caddr[3:0], cs_idx[1:0], clkdiv[7:0] (with auto-
// increment of taddr / caddr on every CPU access to $C0F0 / $C0F1).
// Generates the CPU-side SRAM access vectors used when busy=0, and a
// 1-clk go_pulse on every successful $C0F5 write (i.e. when busy=0).
//
// Design reference: docs/docs_design/spi_flash_master_design.md §4 + §6.4
// -----------------------------------------------------------------------------
module spi_flash_regs (
    input  wire        clk,
    input  wire        reset_n,

    // CPU bus
    input  wire [7:0]  cpu_din,
    input  wire        cpu_rw,
    input  wire        cpu_phi,

    // Decoded selects (from spi_flash_addr_decode)
    input  wire        addr_data1,
    input  wire        addr_data2,
    input  wire        addr_taddr,
    input  wire        addr_clkdiv,
    input  wire        addr_caddr,
    input  wire        addr_ctrl,
    input  wire        addr_status,

    // Engine status / launch handshake
    input  wire        busy,
    output reg         go_pulse,

    // Live register outputs (used by engine)
    output reg  [1:0]  cs_idx,
    output reg  [7:0]  clkdiv,

    // CPU-side SRAM access vectors (used by the top-level mux when !busy)
    output reg  [11:0] cpu_temp_addr,
    output reg  [7:0]  cpu_temp_d,
    output reg         cpu_temp_wren,
    output reg         cpu_temp_rden,

    output reg  [3:0]  cpu_cmd_addr,
    output reg  [7:0]  cpu_cmd_d,
    output reg         cpu_cmd_wren,
    output reg         cpu_cmd_rden,

    // CPU read MUX for register reads ($C0F2..$C0F6)
    output reg  [7:0]  cpu_dout_regs
);

    // -------------------------------------------------------------------------
    // Internal pointers and registers
    // -------------------------------------------------------------------------
    reg [11:0] taddr;
    reg [3:0]  caddr;

    // -------------------------------------------------------------------------
    // Per-clk update of pointers, cs_idx, clkdiv, go_pulse
    // -------------------------------------------------------------------------
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            taddr     <= 12'h000;
            caddr     <= 4'h0;
            cs_idx    <= 2'h0;
            clkdiv    <= 8'h03;
            go_pulse  <= 1'b0;
        end else begin
            go_pulse <= 1'b0;

            if (cpu_phi) begin
                // Pointer-register writes (always allowed; the proposal
                // permits CPU access during busy with "undefined" behaviour
                // for the data path — but updating the pointer registers
                // while the engine runs is harmless because the engine
                // owns the SRAM mux during busy).
                if (addr_taddr  && !cpu_rw) taddr  <= {cpu_din[7:0], 4'h0};
                if (addr_caddr  && !cpu_rw) caddr  <= cpu_din[3:0];
                if (addr_clkdiv && !cpu_rw) clkdiv <= cpu_din;

                // Control register write: latch chip-select index and
                // launch the FSM (only when not currently busy).
                if (addr_ctrl && !cpu_rw && !busy) begin
                    cs_idx   <= cpu_din[1:0];
                    go_pulse <= 1'b1;
                end

                // Auto-increment on data-port access (read OR write).
                // The mux below issues the actual SRAM cycle on the same
                // clk; the pointer update lands on the same posedge edge
                // so the next CPU bus cycle (many clks later) sees the
                // incremented value.
                if (addr_data1) taddr <= taddr + 12'h001;
                if (addr_data2) caddr <= caddr + 4'h1;

                // NOTE: $C0F2 write and $C0F0 access in the same cpu_phi
                // is mechanically impossible (decoders are mutually
                // exclusive on cpu_addr) so the two `<= taddr ...` writes
                // above never race.
            end
        end
    end

    // -------------------------------------------------------------------------
    // CPU-side SRAM access vectors
    //
    // Default: continuously read the current pointer location so the
    // BRAM `q` always reflects the byte the CPU is about to consume.
    // On the cpu_phi where the CPU writes $C0F0 / $C0F1, switch the
    // SRAM into a single-clk write at the same address (the auto-
    // increment above moves the pointer for the next access).
    // -------------------------------------------------------------------------
    wire data1_write_now = cpu_phi && addr_data1 && !cpu_rw;
    wire data2_write_now = cpu_phi && addr_data2 && !cpu_rw;

    always @(*) begin
        // Temp SRAM (4 KiB)
        cpu_temp_addr = taddr;
        cpu_temp_d    = cpu_din;
        cpu_temp_wren = data1_write_now;
        cpu_temp_rden = ~data1_write_now;

        // Cmd SRAM (16 B)
        cpu_cmd_addr = caddr;
        cpu_cmd_d    = cpu_din;
        cpu_cmd_wren = data2_write_now;
        cpu_cmd_rden = ~data2_write_now;
    end

    // -------------------------------------------------------------------------
    // CPU read MUX for the *register* addresses ($C0F2..$C0F6). The data
    // ports ($C0F0/$C0F1) are muxed at the top level directly from each
    // SRAM's `q`.
    // -------------------------------------------------------------------------
    always @(*) begin
        cpu_dout_regs = 8'h00;
        if      (addr_taddr  && cpu_rw) cpu_dout_regs = taddr[11:4];
        else if (addr_clkdiv && cpu_rw) cpu_dout_regs = clkdiv;
        else if (addr_caddr  && cpu_rw) cpu_dout_regs = {4'h0, caddr};
        else if (addr_ctrl   && cpu_rw) cpu_dout_regs = {6'h00, cs_idx};
        else if (addr_status && cpu_rw) cpu_dout_regs = {busy, 7'h00};
    end

endmodule
