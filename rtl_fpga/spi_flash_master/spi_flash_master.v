// -----------------------------------------------------------------------------
// spi_flash_master — Top-level wrapper for the SPI-master flash controller.
//
// Pure structural composition of:
//   spi_flash_addr_decode — combinational $C0F0..$C0F6 decode
//   spi_flash_regs        — register file (taddr/caddr/cs_idx/clkdiv)
//                            + auto-increment + CPU read MUX
//   spi_flash_engine      — SPI-master FSM, SCLK divider, MISO sync, CS MUX
//   spi_flash_sram_4k     — 4 KiB temporary SRAM (program source / read dest)
//   spi_flash_sram_16     — 16-byte command/data SRAM
//
// The top owns the SRAM-port arbiter (engine when busy, CPU otherwise)
// and the final cpu_dout MUX (registered SRAM `q` for $C0F0/$C0F1,
// register file output for the rest).
//
// Design reference: docs/docs_design/spi_flash_master_design.md
// -----------------------------------------------------------------------------
module spi_flash_master (
    input  wire        clk,
    input  wire        reset_n,

    // CPU bus (filtered to the $C0xx page by the parent's `cs_spi_flash`)
    input  wire [7:0]  cpu_addr,
    input  wire [7:0]  cpu_din,
    output reg  [7:0]  cpu_dout,
    input  wire        cpu_rw,
    input  wire        cpu_phi,

    input  wire        cs_spi_flash,
    output wire        spi_flash_bus_cs,

    // SPI pads
    input  wire        m_spi_miso,
    output wire        m_spi_mosi,
    output wire        m_spi_sclk,
    output wire        m_spi_cs0,
    output wire        m_spi_cs1,
    output wire        m_spi_cs2,
    output wire        m_spi_cs3
);

    // -------------------------------------------------------------------------
    // Address decode
    // -------------------------------------------------------------------------
    wire addr_data1, addr_data2, addr_taddr, addr_clkdiv,
         addr_caddr, addr_ctrl, addr_status, any_decode;

    spi_flash_addr_decode u_addr (
        .cpu_addr     (cpu_addr),
        .cs_spi_flash (cs_spi_flash),
        .addr_data1   (addr_data1),
        .addr_data2   (addr_data2),
        .addr_taddr   (addr_taddr),
        .addr_clkdiv  (addr_clkdiv),
        .addr_caddr   (addr_caddr),
        .addr_ctrl    (addr_ctrl),
        .addr_status  (addr_status),
        .any_decode   (any_decode)
    );

    // The CPU-read mux qualifier: assert bus_cs for any read inside our
    // window (matches the convention used by io_disk_ii).
    assign spi_flash_bus_cs = any_decode & cpu_rw;

    // -------------------------------------------------------------------------
    // Register file + CPU-side SRAM access vectors + register read MUX
    // -------------------------------------------------------------------------
    wire        go_pulse;
    wire [1:0]  cs_idx;
    wire [7:0]  clkdiv;
    wire        busy;

    wire [11:0] cpu_temp_addr;
    wire [7:0]  cpu_temp_d;
    wire        cpu_temp_wren, cpu_temp_rden;
    wire [3:0]  cpu_cmd_addr;
    wire [7:0]  cpu_cmd_d;
    wire        cpu_cmd_wren, cpu_cmd_rden;

    wire [7:0]  cpu_dout_regs;

    spi_flash_regs u_regs (
        .clk            (clk),
        .reset_n        (reset_n),
        .cpu_din        (cpu_din),
        .cpu_rw         (cpu_rw),
        .cpu_phi        (cpu_phi),
        .addr_data1     (addr_data1),
        .addr_data2     (addr_data2),
        .addr_taddr     (addr_taddr),
        .addr_clkdiv    (addr_clkdiv),
        .addr_caddr     (addr_caddr),
        .addr_ctrl      (addr_ctrl),
        .addr_status    (addr_status),
        .busy           (busy),
        .go_pulse       (go_pulse),
        .cs_idx         (cs_idx),
        .clkdiv         (clkdiv),
        .cpu_temp_addr  (cpu_temp_addr),
        .cpu_temp_d     (cpu_temp_d),
        .cpu_temp_wren  (cpu_temp_wren),
        .cpu_temp_rden  (cpu_temp_rden),
        .cpu_cmd_addr   (cpu_cmd_addr),
        .cpu_cmd_d      (cpu_cmd_d),
        .cpu_cmd_wren   (cpu_cmd_wren),
        .cpu_cmd_rden   (cpu_cmd_rden),
        .cpu_dout_regs  (cpu_dout_regs)
    );

    // -------------------------------------------------------------------------
    // SPI engine + SRAM access vectors
    // -------------------------------------------------------------------------
    wire [7:0]  temp_q;
    wire [7:0]  cmd_q;

    wire [11:0] eng_temp_addr;
    wire [7:0]  eng_temp_d;
    wire        eng_temp_wren, eng_temp_rden;
    wire [3:0]  eng_cmd_addr;
    wire [7:0]  eng_cmd_d;
    wire        eng_cmd_wren, eng_cmd_rden;

    spi_flash_engine u_engine (
        .clk            (clk),
        .reset_n        (reset_n),
        .go_pulse       (go_pulse),
        .cs_idx         (cs_idx),
        .clkdiv         (clkdiv),
        .busy           (busy),
        .temp_q         (temp_q),
        .cmd_q          (cmd_q),
        .eng_temp_addr  (eng_temp_addr),
        .eng_temp_d     (eng_temp_d),
        .eng_temp_wren  (eng_temp_wren),
        .eng_temp_rden  (eng_temp_rden),
        .eng_cmd_addr   (eng_cmd_addr),
        .eng_cmd_d      (eng_cmd_d),
        .eng_cmd_wren   (eng_cmd_wren),
        .eng_cmd_rden   (eng_cmd_rden),
        .m_spi_miso     (m_spi_miso),
        .m_spi_mosi     (m_spi_mosi),
        .m_spi_sclk     (m_spi_sclk),
        .m_spi_cs0      (m_spi_cs0),
        .m_spi_cs1      (m_spi_cs1),
        .m_spi_cs2      (m_spi_cs2),
        .m_spi_cs3      (m_spi_cs3)
    );

    // -------------------------------------------------------------------------
    // SRAM access mux: engine owns the ports when busy, CPU otherwise.
    // -------------------------------------------------------------------------
    wire [11:0] sram_temp_addr = busy ? eng_temp_addr : cpu_temp_addr;
    wire [7:0]  sram_temp_d    = busy ? eng_temp_d    : cpu_temp_d;
    wire        sram_temp_wren = busy ? eng_temp_wren : cpu_temp_wren;
    wire        sram_temp_rden = busy ? eng_temp_rden : cpu_temp_rden;

    wire [3:0]  sram_cmd_addr  = busy ? eng_cmd_addr  : cpu_cmd_addr;
    wire [7:0]  sram_cmd_d     = busy ? eng_cmd_d     : cpu_cmd_d;
    wire        sram_cmd_wren  = busy ? eng_cmd_wren  : cpu_cmd_wren;
    wire        sram_cmd_rden  = busy ? eng_cmd_rden  : cpu_cmd_rden;

    spi_flash_sram_4k u_temp_sram (
        .clock   (clk),
        .address (sram_temp_addr),
        .wren    (sram_temp_wren),
        .rden    (sram_temp_rden),
        .d       (sram_temp_d),
        .q       (temp_q)
    );

    spi_flash_sram_16 u_cmd_sram (
        .clock   (clk),
        .address (sram_cmd_addr),
        .wren    (sram_cmd_wren),
        .rden    (sram_cmd_rden),
        .d       (sram_cmd_d),
        .q       (cmd_q)
    );

    // -------------------------------------------------------------------------
    // CPU read MUX
    //
    // $C0F0 / $C0F1 return the registered BRAM q directly.
    // All other in-window addresses come from the register file's MUX.
    // -------------------------------------------------------------------------
    always @(*) begin
        cpu_dout = 8'h00;
        if (cs_spi_flash && cpu_rw) begin
            if      (addr_data1) cpu_dout = temp_q;
            else if (addr_data2) cpu_dout = cmd_q;
            else                 cpu_dout = cpu_dout_regs;
        end
    end

endmodule
