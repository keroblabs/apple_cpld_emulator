// -----------------------------------------------------------------------------
// mmu_cpu_cache
//
// Single-line direct-mapped 32-bit read cache for the CPU port (§10).
//
// Tag width: 22 bits = phys_addr[23:2] (post-shuffle).  Byte lane is
// selected by phys_addr[1:0] (post-shuffle, supplied by the wrapper).
//
// Writes are write-through and invalidate the line when they hit.
// Any banking-related soft-switch edge invalidates the line as well
// (because the same logical address may now map to a different physical
// address).
// -----------------------------------------------------------------------------
module mmu_cpu_cache (
    input  wire        clk,
    input  wire        reset_n,

    input  wire [23:0] cpu_phys_addr,   // post-shuffle CPU physical address
    input  wire        cpu_rw,
    input  wire        cpu_access,      // CPU slot edge / new request
    input  wire        cpu_wr_pulse,    // CPU SDRAM write going out this cycle

    input  wire [31:0] mem_rdata,
    input  wire        mem_rdata_valid_cpu, // tagged: this fill is for the CPU

    // banking soft-switch invalidate triggers
    input  wire        SW_RAMRD,
    input  wire        SW_RAMWRT,
    input  wire        SW_ALTZP,
    input  wire        SW_80STORE,
    input  wire        SW_PAGE2,
    input  wire        SW_INTCXROM,
    input  wire        SW_INTC3ROM,
    input  wire        SW_LCRAM,
    input  wire        SW_LCBNK2,
    input  wire [7:0]  SW_BANK_SEL,
    input  wire        SW_BOOTROM,
    input  wire        SW_SHR,

    output wire [7:0]  cache_byte,
    output wire        cache_hit
);

    reg [31:0] cache_word;
    reg [21:0] cache_tag;
    reg        cache_valid;

    wire [21:0] req_tag = cpu_phys_addr[23:2];
    wire [1:0]  byte_sel = cpu_phys_addr[1:0];

    assign cache_hit = cache_valid && (cache_tag == req_tag) && cpu_rw && cpu_access;

    reg [7:0] sel_byte;
    always @(*) begin
        case (byte_sel)
            2'b00:   sel_byte = cache_word[7:0];
            2'b01:   sel_byte = cache_word[15:8];
            2'b10:   sel_byte = cache_word[23:16];
            default: sel_byte = cache_word[31:24];
        endcase
    end
    assign cache_byte = sel_byte;

    // ---- soft-switch edge detection (banking changes) --------------------------
    reg  sw_ramrd_d, sw_ramwrt_d, sw_altzp_d, sw_80store_d, sw_page2_d;
    reg  sw_intcxrom_d, sw_intc3rom_d, sw_lcram_d, sw_lcbnk2_d, sw_bootrom_d;
    reg  sw_shr_d;
    reg  [7:0] sw_bank_sel_d;

    wire sw_change =
         (SW_RAMRD     ^ sw_ramrd_d)    |
         (SW_RAMWRT    ^ sw_ramwrt_d)   |
         (SW_ALTZP     ^ sw_altzp_d)    |
         (SW_80STORE   ^ sw_80store_d)  |
         (SW_PAGE2     ^ sw_page2_d)    |
         (SW_INTCXROM  ^ sw_intcxrom_d) |
         (SW_INTC3ROM  ^ sw_intc3rom_d) |
         (SW_LCRAM     ^ sw_lcram_d)    |
         (SW_LCBNK2    ^ sw_lcbnk2_d)   |
         (SW_BOOTROM   ^ sw_bootrom_d)  |
         (SW_SHR       ^ sw_shr_d)      |
         (|(SW_BANK_SEL ^ sw_bank_sel_d));

    wire wr_invalidate = cpu_wr_pulse && cache_valid &&
                         (cache_tag == req_tag);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            cache_word    <= 32'h0;
            cache_tag     <= 22'h0;
            cache_valid   <= 1'b0;
            sw_ramrd_d    <= 1'b0;
            sw_ramwrt_d   <= 1'b0;
            sw_altzp_d    <= 1'b0;
            sw_80store_d  <= 1'b0;
            sw_page2_d    <= 1'b0;
            sw_intcxrom_d <= 1'b0;
            sw_intc3rom_d <= 1'b0;
            sw_lcram_d    <= 1'b0;
            sw_lcbnk2_d   <= 1'b0;
            sw_bootrom_d  <= 1'b0;
            sw_shr_d      <= 1'b0;
            sw_bank_sel_d <= 8'h00;
        end else begin
            sw_ramrd_d    <= SW_RAMRD;
            sw_ramwrt_d   <= SW_RAMWRT;
            sw_altzp_d    <= SW_ALTZP;
            sw_80store_d  <= SW_80STORE;
            sw_page2_d    <= SW_PAGE2;
            sw_intcxrom_d <= SW_INTCXROM;
            sw_intc3rom_d <= SW_INTC3ROM;
            sw_lcram_d    <= SW_LCRAM;
            sw_lcbnk2_d   <= SW_LCBNK2;
            sw_bootrom_d  <= SW_BOOTROM;
            sw_shr_d      <= SW_SHR;
            sw_bank_sel_d <= SW_BANK_SEL;

            if (sw_change || wr_invalidate) begin
                cache_valid <= 1'b0;
            end else if (mem_rdata_valid_cpu) begin
                cache_word  <= mem_rdata;
                cache_tag   <= req_tag;
                cache_valid <= 1'b1;
            end
        end
    end

endmodule
