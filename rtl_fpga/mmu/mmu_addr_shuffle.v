// -----------------------------------------------------------------------------
// mmu_addr_shuffle
//
// Combinational A0<->A16 shuffle (apple2_memory_design.md §6).
//
// Two shuffle windows exist:
//   - $00 / $01  (in[23:17] == 7'b0000000)  — always active
//   - $E0 / $E1  (in[23:17] == 7'b1110000)  — active only when
//     `disable_e0e1` is low (i.e. legacy Apple IIe modes)
//
// When SHR mode is active the caller asserts `disable_e0e1` so that
// $E0/$E1 accesses pass through un-shuffled.  SHR pixel data in $E1 is
// linear (consecutive bytes in one bank); interleaving it with $E0
// would halve the effective bandwidth per 32-bit read.
//
// $00/$01 shuffle is never gated because code, stack, and IIe-banking
// data always rely on the MAIN/AUX interleaved layout.
//
// Pure combinational — the switch takes effect immediately; no pipeline
// flush is required.
// -----------------------------------------------------------------------------
module mmu_addr_shuffle (
    input  wire [23:0] in_addr,
    input  wire        disable_e0e1,   // 1 = suppress $E0/$E1 shuffle (SHR)
    output wire [23:0] out_addr
);

    wire in_00_01 = (in_addr[23:17] == 7'b0000000);
    wire in_E0_E1 = (in_addr[23:17] == 7'b1110000) & ~disable_e0e1;
    wire shuffle  = in_00_01 | in_E0_E1;

    assign out_addr[23:17] = in_addr[23:17];
    assign out_addr[16:1]  = shuffle ? in_addr[15:0] : in_addr[16:1];
    assign out_addr[0]     = shuffle ? ~in_addr[16]  : in_addr[0];

endmodule
