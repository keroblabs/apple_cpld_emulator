module block_storage (

    input           RESET,
    input           CLK_14M,

    input           init_strobe,
    input           read_strobe,
    output          read_ready,

    output [7:0]    data_out
);

    localparam STATE_IDLE  = 2'b00;
    localparam STATE_START = 2'b01;
    localparam STATE_WAIT  = 2'b10;
    localparam STATE_DONE  = 2'b11;
    localparam READ_DELAY  = 6'd40; // 40 cycles delay for read operation

    assign data_out = data_out_reg;
    assign read_ready = read_ready_reg;

    // Memory array
    reg [7:0] memory_array [0:255];
    initial begin
        $readmemh("bootrom.hex", memory_array);
    end

    reg [7:0] data_out_reg;
    reg [7:0] read_address;
    reg [1:0] state;
    reg [5:0] delay_counter;
    reg read_ready_reg;

    always @(posedge CLK_14M) begin
        if (!RESET) begin
            read_address        <= 8'b0;
            read_ready_reg      <= 1'b0;
            state               <= STATE_IDLE;
            delay_counter       <= 6'b0;

        end else begin
            if (init_strobe) begin
                read_address    <= 8'b0;
                read_ready_reg  <= 1'b0;
                state           <= STATE_IDLE;
            end else begin
                case (state)
                    STATE_IDLE: begin
                        if (read_strobe) begin
                            read_ready_reg  <= 1'b0;
                            delay_counter   <= READ_DELAY;
                            state           <= STATE_START;
                        end
                    end

                    STATE_START: begin
                        if (delay_counter == 6'b0) begin
                            state <= STATE_WAIT;
                            read_ready_reg  <= 1'b1;
                            data_out_reg <= memory_array[read_address];
                        end else begin
                            delay_counter <= delay_counter - 1'b1;
                        end
                    end

                    STATE_WAIT: begin
                        if (read_strobe) begin
                            delay_counter   <= READ_DELAY;
                            read_address    <= read_address + 1'b1;
                            state           <= STATE_START;
                            read_ready_reg  <= 1'b0;
                        end
                    end

                    STATE_DONE: begin
                        read_ready_reg <= 1'b1;
                        state <= STATE_IDLE;
                    end
                endcase
            end
        end
    end

endmodule
