// Proof-of-concept sequential 256-byte reader. No vendor primitive yet.
// CPU-facing strobes are decoded addresses and are sampled exactly once,
// at the falling edge of PHI_0, like the existing MMU write registers.
// A future backend may use CLK_14M and an explicit CDC handshake.
module block_storage (
    input           RESET,
    input           PHI_0,
    input           init_strobe,
    input           read_strobe,
    output          read_ready,
    output [7:0]    data_out
);
    localparam STATE_IDLE  = 2'd0;
    localparam STATE_FETCH = 2'd1;
    localparam STATE_READY = 2'd2;
    // Intentional nonzero latency in CPU cycles to exercise polling.
    localparam READ_DELAY = 3'd3;

    reg [7:0] read_address;
    reg [7:0] data_out_reg;
    reg [1:0] state;
    reg [2:0] delay_counter;
    wire [7:0] image_data;

    boot_storage_image u_image (
        .addr(read_address),
        .data(image_data)
    );

    assign read_ready = (state == STATE_READY);
    assign data_out = read_ready ? data_out_reg : 8'h00;

    always @(negedge PHI_0) begin
        if (!RESET) begin
            read_address <= 8'h00;
            data_out_reg <= 8'h00;
            state <= STATE_IDLE;
            delay_counter <= 3'd0;
        end else if (init_strobe) begin
            // Any write, at any time, restarts and fetches byte zero.
            read_address <= 8'h00;
            state <= STATE_FETCH;
            delay_counter <= READ_DELAY;
        end else begin
            case (state)
                STATE_IDLE: begin
                    // Read while idle/not ready is inert.
                end
                STATE_FETCH: begin
                    if (delay_counter == 3'd1) begin
                        data_out_reg <= image_data;
                        state <= STATE_READY;
                        delay_counter <= 3'd0;
                    end else begin
                        delay_counter <= delay_counter - 1'b1;
                    end
                end
                STATE_READY: begin
                    if (read_strobe) begin
                        // Data remained stable for the entire CPU read.
                        // POC has only 256 bytes: stop at the end, no wrap.
                        if (read_address == 8'hFF) begin
                            state <= STATE_IDLE;
                        end else begin
                            read_address <= read_address + 1'b1;
                            delay_counter <= READ_DELAY;
                            state <= STATE_FETCH;
                        end
                    end
                end
                default: state <= STATE_IDLE;
            endcase
        end
    end
endmodule
