// -----------------------------------------------------------------------------
// pixel_fifo — 32-bit synchronous FIFO between apple2_memory and renderers
//
// Source: apple2_video_design.md §6.  Single clock domain (clk).
//
//   Depth         : 64 words (256 B)
//   Width         : 32 bits
//   Back-pressure : data_req = !full && enable
//
// On `fifo_reset` the FIFO drains in one clock (used on SHR↔legacy switch).
// -----------------------------------------------------------------------------
module pixel_fifo #(
    parameter DEPTH_LOG2 = 6        // 2^6 = 64 words
)(
    input  wire        clk,
    input  wire        reset_n,
    input  wire        fifo_reset,      // synchronous flush

    // Write side (memory controller)
    input  wire [31:0] din,
    input  wire        wr_en,           // = video_data_valid
    output wire        data_req,        // = !full && enable
    input  wire        enable,          // gate (vga_active & !v_blanking)

    // Read side (renderers)
    input  wire        rd_en,
    output wire [31:0] dout,
    output wire        empty,
    output wire        full
);

    localparam DEPTH = (1 << DEPTH_LOG2);

    reg [31:0]            mem [0:DEPTH-1];
    reg [DEPTH_LOG2-1:0]  rd_ptr;
    reg [DEPTH_LOG2-1:0]  wr_ptr;
    reg [DEPTH_LOG2:0]    count;

    assign empty    = (count == 0);
    assign full     = (count == DEPTH);
    assign dout     = mem[rd_ptr];
    assign data_req = enable && !full;

    // Effective write/read after gating
    wire do_wr = wr_en && !full;
    wire do_rd = rd_en && !empty;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            rd_ptr <= {DEPTH_LOG2{1'b0}};
            wr_ptr <= {DEPTH_LOG2{1'b0}};
            count  <= {(DEPTH_LOG2+1){1'b0}};
        end else if (fifo_reset) begin
            rd_ptr <= {DEPTH_LOG2{1'b0}};
            wr_ptr <= {DEPTH_LOG2{1'b0}};
            count  <= {(DEPTH_LOG2+1){1'b0}};
        end else begin
            if (do_wr) begin
                mem[wr_ptr] <= din;
                wr_ptr      <= wr_ptr + 1'b1;
            end
            if (do_rd) begin
                rd_ptr <= rd_ptr + 1'b1;
            end
            case ({do_wr, do_rd})
                2'b10: count <= count + 1'b1;
                2'b01: count <= count - 1'b1;
                default: ;   // both or neither: no change
            endcase
        end
    end

endmodule
