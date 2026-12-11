// -----------------------------------------------------------------------------
// snoop_unit — CPU-write snoop for SHR SCB and palette
//
// Source: apple2_video_design.md §7.
//
// Monitors the CPU bus and, on any write within the SCB ($9D00..$9DC7) or
// palette ($9E00..$9FFF) region of banks $E1 or $01 (SHADOW), forwards
// the write to the SCB / palette BRAMs.
//
// Outputs are combinational select / data signals consumed by the BRAM
// instances; the BRAMs do the actual flop on `clk`.
// -----------------------------------------------------------------------------
module snoop_unit (
    input  wire        clk,
    input  wire        reset_n,

    // CPU bus (passive)
    input  wire [23:0] cpu_addr,
    input  wire [7:0]  cpu_din,
    input  wire        cpu_rw,           // 1 = read, 0 = write
    input  wire        cpu_write_stb,    // 1-clk pulse: write committed

    // SCB BRAM write port
    output wire        scb_wr_en,
    output wire [7:0]  scb_wr_addr,
    output wire [7:0]  scb_wr_data,

    // Palette BRAM write port
    output wire        pal_wr_en,
    output wire [7:0]  pal_wr_addr,
    output wire [3:0]  pal_wr_data_r,
    output wire [7:0]  pal_wr_data_gb,
    output wire        pal_wr_mask_r,
    output wire        pal_wr_mask_gb
);

    // ---- Bank match: $E1 native, or $01 via SHADOW ----------------------
    wire bank_match = (cpu_addr[23:16] == 8'hE1) ||
                      (cpu_addr[23:16] == 8'h01);

    // ---- SCB region: $9D00..$9DC7 ---------------------------------------
    wire scb_hit = bank_match &&
                   (cpu_addr[15:0] >= 16'h9D00) &&
                   (cpu_addr[15:0] <= 16'h9DC7);

    // ---- Palette region: $9E00..$9FFF -----------------------------------
    wire pal_hit = bank_match &&
                   ((cpu_addr[15:8] == 8'h9E) ||
                    (cpu_addr[15:8] == 8'h9F));

    wire is_write = cpu_write_stb && !cpu_rw;

    // ---- SCB write -----------------------------------------------------
    assign scb_wr_en   = is_write && scb_hit;
    assign scb_wr_addr = cpu_addr[7:0];          // 0..199
    assign scb_wr_data = cpu_din;

    // ---- Palette write -------------------------------------------------
    //
    // Address inside the 512-byte palette region:
    //   bits[8:1] = {pal[3:0], col[3:0]}
    //   bit  [0]  = half (0 = R high byte, 1 = GB low byte)
    //
    // Two-byte encoding from the IIGS firmware:
    //   even offset (addr[0]=0) → byte = { 0000, R[3:0] }
    //   odd  offset (addr[0]=1) → byte = { G[3:0], B[3:0] }
    //
    // Layout note: the design doc states "high byte = R, low byte = GB",
    // and palette bytes are stored little-endian in memory (col*2 = R-high,
    // col*2+1 = GB-low).  Therefore addr[0]==0 → R nibble update, and
    // addr[0]==1 → GB byte update.  Either ordering is acceptable because
    // software always writes both bytes (see §7.3 note re. one-cycle
    // glitches).
    // --------------------------------------------------------------------
    wire pal_write     = is_write && pal_hit;
    wire pal_half_gb   = cpu_addr[0];

    assign pal_wr_en      = pal_write;
    assign pal_wr_addr    = cpu_addr[8:1];
    assign pal_wr_data_r  = cpu_din[3:0];
    assign pal_wr_data_gb = cpu_din;
    assign pal_wr_mask_r  = !pal_half_gb;
    assign pal_wr_mask_gb =  pal_half_gb;

    // Suppress lint on otherwise-unused inputs --------------------------------
    // (clk / reset_n are passed through to BRAMs separately; declared here
    //  for hierarchical clarity)
    wire _unused_ok = &{1'b0, clk, reset_n};

endmodule
