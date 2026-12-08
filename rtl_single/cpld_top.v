module cpld_top(
    input           RESET,
    input           CLK_14M,
    input           CPU_RW,
    input  [15:0]   ADDR,

    input           DMA_N,
    input           MODE_SEL,
    output          PHI2_O,
    output          BUS_N,

    input           spi_cs,
    input           spi_clk,
    input           spi_mosi,
    output          spi_miso,

    inout  [7:0]    DATA,
    output          DATA_EN_N,

    // Physical SRAM address bits A18..A8. CPU A7..A0 are wired directly.
    output [18:8]   MEM_ADDR_OUT,
    output          RAM_EN_N,
    output          BUS_RD_N,
    output          BUS_WR_N,

    output          DEVSEL_N,
    output          C0BX_N,
    output          IOSEL_N,
    output          IOSTB_N,

    output          CAS_OUT,
    output          SPK_OUT,

    output          AN0,
    output          AN1,
    output          AN2,
    output          AN3,

    input           VIDEO_VLB,
    input           CAS_IN
);

// DATA_EN_N reports the selected internal CPLD data source, including the
// synthesized bootstrap overlay. DATA__en reports actual physical drive.
assign          dbus_in       = DATA;

wire mmu_ram_en_n, mmu_bus_rd_n, mmu_bus_wr_n;
wire [7:0] cpld_data_out;
reg boot_active;
wire boot_bus = boot_active & RESET & DMA_N;
// Only the synthesised 64-byte Stage 0 ROM overlays $FFC0-$FFFF. Stage 1 is
// downloaded into MAIN SRAM and executes below this range while boot is active.
wire boot_rom_select = boot_bus & CPU_RW & (&ADDR[15:6]);
wire boot_exit_select = boot_bus & ~CPU_RW & (ADDR == 16'hC046);
wire boot_select = boot_rom_select | boot_exit_select;
wire [7:0] boot_instruction;

always @(negedge PHI_0) begin
    if (!RESET)
        boot_active <= 1'b1;
    else if (boot_exit_select)
        boot_active <= 1'b0;
end

boot_stage0_rom u_boot_rom (
    .addr(ADDR[5:0]),
    .data(boot_instruction)
);

assign DATA_EN_N = dbus_en & ~boot_select;
wire cpld_data_drive = ~DATA_EN_N & CPU_RW & RESET & DMA_N & PH3;
assign DATA = cpld_data_drive ? cpld_data_out : 8'bzzzzzzzz;
assign cpld_data_out = boot_rom_select ? boot_instruction : dbus_out;
// Mask the physical SRAM select and both shared strobes while the direct ROM
// or C046 handoff owns the cycle.
assign RAM_EN_N = mmu_ram_en_n | boot_select;
assign BUS_RD_N = mmu_bus_rd_n | boot_select;
assign BUS_WR_N = mmu_bus_wr_n | boot_select;

// The same free-running divider and delayed PH3 phase are used in hardware
// and Verilator. Both phases are read-only scheduler observations; neither
// adds a package pin or a host-driven CPU clock.
wire PHI_0 /* verilator public_flat_rd */;
wire PH3 /* verilator public_flat_rd */;
clock_block u_clock_block (
    .CLK_14M         (CLK_14M),
    .PHI_0           (PHI_0),
    .PH3             (PH3)
);

assign          PHI2_O        = PHI_0 & DMA_N;
assign          BUS_N         = ~DMA_N;

wire  [7:0]     dbus_in;
wire  [7:0]     dbus_out;

wire            dbus_en;

wire            D7_c01x;
wire            D7_c06x;

wire            DHIRES_state_n;
wire            KBDSEL_n;
wire            C01X_N;
wire            C06X_N;
wire            C0FX_N;
wire            PDL_STROBE_n;

wire            PDL0;
wire            PDL1;
wire            PDL2;
wire            PDL3;

wire            reg_sw0;
wire            reg_sw1;
wire            reg_sw2;

wire [7:0]      reg_wr_data;

wire  [6:0]     reg_kbd_data;
wire  [7:0]     reg_rd_data;

wire            reg_wr_pending_set;
wire            reg_rd_pending_clr;
wire            reg_kbd_pending_clr;

wire            reg_wr_pending_state;
wire            reg_rd_pending_state;
wire            kbd_pending_wire;
wire  [7:0]     reg_paddle_0;
wire  [7:0]     reg_paddle_1;
wire  [7:0]     reg_paddle_2;
wire  [7:0]     reg_paddle_3;

wire            EXP16_BANK;
wire            EXP16_RAM;
wire            EXP16_WRITE;

wire            SW_PAGE2;
wire            SW_HIRES;
wire            SW_RAMRD;
wire            SW_RAMWR;
wire            SW_ALTZP;
wire            SW_SLOTXROM;
wire            SW_SLOT3ROM;
wire            SW_80STORE;

wire            C0XX_N;

paddle_block u_paddle_block (
    .CLK_14M            (CLK_14M),
    .PHI_0              (PHI_0),
    .RESET              (RESET),

    .PDL_STROBE_n       (PDL_STROBE_n),

    .PDL_VALUE_0        (reg_paddle_0),
    .PDL_VALUE_1        (reg_paddle_1),
    .PDL_VALUE_2        (reg_paddle_2),
    .PDL_VALUE_3        (reg_paddle_3),

    .PDL0               (PDL0),
    .PDL1               (PDL1),
    .PDL2               (PDL2),
    .PDL3               (PDL3)
);

io_common u_io_common (
    // Inputs
    .RESET              (RESET),
    .PHI_0              (PHI_0),
    .PH3                (PH3),
    .CPU_RW             (CPU_RW),
    .DMA_N              (DMA_N),
    .MODE_SEL           (MODE_SEL),
    .BOOT_ACTIVE        (boot_active),
    .C0XX_N             (C0XX_N),
    .ADDR               (ADDR[7:0]),

    .DHIRES_state_n     (DHIRES_state_n),
    .PDL_STROBE_n       (PDL_STROBE_n),
    .KBDSEL_n           (KBDSEL_n),
    .DEVSEL_N           (DEVSEL_N),
    .C01X_N             (C01X_N),
    .C06X_N             (C06X_N),
    .C0BX_N             (C0BX_N),
    .C0FX_N             (C0FX_N),

    .D7_c01x            (D7_c01x),
    .D7_c06x            (D7_c06x),

    .CAS_OUT            (CAS_OUT),
    .SPK_OUT            (SPK_OUT),

    .EXP16_BANK         (EXP16_BANK),
    .EXP16_RAM          (EXP16_RAM),
    .EXP16_WRITE        (EXP16_WRITE),

    .SW_RAMRD           (SW_RAMRD),
    .SW_RAMWR           (SW_RAMWR),
    .SW_SLOTXROM        (SW_SLOTXROM),
    .SW_SLOT3ROM        (SW_SLOT3ROM),
    .SW_ALTZP           (SW_ALTZP),
    .SW_80STORE         (SW_80STORE),

    .SW_PAGE2           (SW_PAGE2),
    .SW_HIRES           (SW_HIRES),

    .AN0                (AN0),
    .AN1                (AN1),
    .AN2                (AN2),
    .AN3                (AN3),    

    .KBD_PENDING_IN     (kbd_pending_wire),
    .VIDEO_VLB          (VIDEO_VLB),
    .CAS_IN             (CAS_IN),
    .SW0                (reg_sw0),
    .SW1                (reg_sw1),
    .SW2                (reg_sw2),

    .PDL0               (PDL0),
    .PDL1               (PDL1),
    .PDL2               (PDL2),
    .PDL3               (PDL3)
);

iomem_block iomem_instance (
    .CLK_14M                   (CLK_14M),
    .RESET                     (RESET),
    .PHI_0                     (PHI_0),
    .CPU_RW                    (CPU_RW),
    .ADDR                      (ADDR[1:0]),

    .D7_c01x                   (D7_c01x),
    .D7_c06x                   (D7_c06x),
    .AN3                       (AN3),    

    .C01X_N                    (C01X_N),
    .C06X_N                    (C06X_N),
    .C0FX_N                    (C0FX_N),
    .KBDSEL_n                  (KBDSEL_n),
    .DHIRES_state_n            (DHIRES_state_n),

    .dbus_in                   (dbus_in),
    .dbus_out                  (dbus_out),

    .dbus_en                   (dbus_en),

    .reg_wr_data               (reg_wr_data),

    .reg_kbd_data              (reg_kbd_data),
    .reg_rd_data               (reg_rd_data),

    .reg_wr_pending_set        (reg_wr_pending_set),
    .reg_rd_pending_clr        (reg_rd_pending_clr),
    .reg_kbd_pending_clr       (reg_kbd_pending_clr),

    .reg_wr_pending_state      (reg_wr_pending_state),
    .reg_rd_pending_state      (reg_rd_pending_state),
    .reg_kbd_pending_state     (kbd_pending_wire)
);

spi_iface u_spi_iface (
    .reset                  (RESET),
    .CLK_14M                (CLK_14M),
    .phi0                   (PHI_0),
    .spi_cs                 (spi_cs),
    .spi_clk                (spi_clk),
    .spi_mosi               (spi_mosi),
    .spi_miso               (spi_miso),

    .reg_wr_data            (reg_wr_data),

    .reg_rd_data            (reg_rd_data),
    .reg_kbd_data           (reg_kbd_data),
    .reg_paddle_0           (reg_paddle_0),
    .reg_paddle_1           (reg_paddle_1),
    .reg_paddle_2           (reg_paddle_2),
    .reg_paddle_3           (reg_paddle_3),
    .reg_sw0                (reg_sw0),
    .reg_sw1                (reg_sw1),
    .reg_sw2                (reg_sw2),

    .reg_wr_pending_set     (reg_wr_pending_set),
    .reg_rd_pending_clr     (reg_rd_pending_clr),
    .reg_kbd_pending_clr    (reg_kbd_pending_clr),

    .reg_wr_pending_state   (reg_wr_pending_state),
    .reg_rd_pending_state   (reg_rd_pending_state),
    .reg_kbd_pending_state  (kbd_pending_wire)
);

mmu_addr u_MMU_addr (
    .CLK_14M        (CLK_14M),
    .ADDR            (ADDR),
    .C073_BANK_DATA  (dbus_in[2:0]),
    .PHI_0           (PHI_0),
    .PH3             (PH3),
    .RESET           (RESET), 
    .DMA_N           (DMA_N),
    .CPU_RW          (CPU_RW),
    .MODE_SEL        (MODE_SEL),
    .BOOT_ACTIVE     (boot_active),

    .EXP16_BANK      (EXP16_BANK),
    .EXP16_WRITE     (EXP16_WRITE),
    .EXP16_RAM       (EXP16_RAM),

    .SW_SLOTXROM     (SW_SLOTXROM),
    .SW_SLOT3ROM     (SW_SLOT3ROM),
    .SW_RAMRD        (SW_RAMRD),
    .SW_RAMWR        (SW_RAMWR),
    .SW_80STORE      (SW_80STORE),
    .SW_ALTZP        (SW_ALTZP),
    .SW_HIRES        (SW_HIRES),
    .SW_PAGE2        (SW_PAGE2),

    .RAM_EN_N        (mmu_ram_en_n),
    .BUS_RD_N        (mmu_bus_rd_n),
    .BUS_WR_N        (mmu_bus_wr_n),

    .IOSEL_N         (IOSEL_N),
    .IOSTB_N         (IOSTB_N),
    .C0XX_N          (C0XX_N),

    .MEM_ADDR_OUT    (MEM_ADDR_OUT)
);

endmodule
