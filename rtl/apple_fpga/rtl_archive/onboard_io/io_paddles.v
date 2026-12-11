// -----------------------------------------------------------------------------
// io_paddles — Four 11-bit paddle counters with any-access trigger ($C070).
//
// Design reference: docs/docs_design/onboard_io_design_2026-03-23.md §6.4, §7
// -----------------------------------------------------------------------------

module io_paddles (
    input  wire        clk,
    input  wire        reset_n,
    input  wire        cpu_phi,
    input  wire        addr_pdl_trig,    // $C07x any access

    input  wire        spi_frame_valid,
    input  wire [4:0]  spi_addr,
    input  wire [10:0] spi_data,

    output reg  [3:0]  pdl_active
);

reg [10:0] pdl_load_val [0:3];
reg [10:0] pdl_counter  [0:3];

integer i;

always @(posedge clk or negedge reset_n) begin
    if (!reset_n) begin
        pdl_load_val[0] <= 11'b0;
        pdl_load_val[1] <= 11'b0;
        pdl_load_val[2] <= 11'b0;
        pdl_load_val[3] <= 11'b0;
        pdl_counter[0]  <= 11'b0;
        pdl_counter[1]  <= 11'b0;
        pdl_counter[2]  <= 11'b0;
        pdl_counter[3]  <= 11'b0;
        pdl_active      <= 4'b0;
    end else begin
        if (spi_frame_valid) begin
            case (spi_addr)
                5'h02: pdl_load_val[0] <= spi_data;
                5'h03: pdl_load_val[1] <= spi_data;
                5'h04: pdl_load_val[2] <= spi_data;
                5'h05: pdl_load_val[3] <= spi_data;
                default: ;
            endcase
        end

        if (cpu_phi && addr_pdl_trig) begin
            for (i = 0; i < 4; i = i + 1) begin
                pdl_active[i]  <= 1'b1;
                pdl_counter[i] <= pdl_load_val[i];
            end
        end

        if (cpu_phi) begin
            for (i = 0; i < 4; i = i + 1) begin
                if (pdl_active[i]) begin
                    if (pdl_counter[i] == 11'b0)
                        pdl_active[i] <= 1'b0;
                    else
                        pdl_counter[i] <= pdl_counter[i] - 11'd1;
                end
            end
        end
    end
end

endmodule
