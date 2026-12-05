module paddle_block(
    input           PHI_0,
    input           RESET,

    input           PDL_STROBE_n,

    input [7:0]     PDL_VALUE_0,
    input [7:0]     PDL_VALUE_1,
    input [7:0]     PDL_VALUE_2,
    input [7:0]     PDL_VALUE_3,

    output reg      PDL0,
    output reg      PDL1,
    output reg      PDL2,
    output reg      PDL3
);

localparam PADDLE_STATE_IDLE         = 2'b00;
localparam PADDLE_STATE_CHARGE       = 2'b01;
localparam PADDLE_STATE_RELEASE      = 2'b10;
localparam PADDLE_STATE_DEFAULT      = 2'b11;

localparam PADDLE_DIVIDER_VALUE      = 4'd12;

localparam TRUE  = 1'b1;
localparam FALSE = 1'b0;

reg [7:0] paddle_count;
reg [3:0] paddle_divider;
reg [1:0] paddle_state;

reg [7:0] paddle_value_0;
reg [7:0] paddle_value_1;
reg [7:0] paddle_value_2;
reg [7:0] paddle_value_3;

always @(posedge PHI_0)
begin
    if (!RESET)
    begin
        paddle_state <= PADDLE_STATE_IDLE;
        paddle_count <= 0;
        paddle_divider <= 0;
        PDL0 <= FALSE;
        PDL1 <= FALSE;
        PDL2 <= FALSE;
        PDL3 <= FALSE;
    end else begin

        case (paddle_state)
            PADDLE_STATE_IDLE: begin
                if (PDL_STROBE_n == FALSE) begin
                    paddle_state <= PADDLE_STATE_CHARGE;
                    paddle_count <= 0;
                    paddle_divider <= 0;
                    
                    PDL0 <= TRUE;
                    PDL1 <= TRUE;
                    PDL2 <= TRUE;
                    PDL3 <= TRUE;

                    // Latch paddle values
                    paddle_value_0 <= PDL_VALUE_0;
                    paddle_value_1 <= PDL_VALUE_1;
                    paddle_value_2 <= PDL_VALUE_2;
                    paddle_value_3 <= PDL_VALUE_3;
                end
            end     

            PADDLE_STATE_CHARGE: begin
                if (paddle_count == paddle_value_0) begin
                    PDL0 <= FALSE;
                end 
                if (paddle_count == paddle_value_1) begin
                    PDL1 <= FALSE;
                end
                if (paddle_count == paddle_value_2) begin
                    PDL2 <= FALSE;
                end
                if (paddle_count == paddle_value_3) begin
                    PDL3 <= FALSE;
                end

                if (paddle_count == 8'hFF) begin
                    paddle_state <= PADDLE_STATE_RELEASE;
                end

                if (paddle_divider == PADDLE_DIVIDER_VALUE) begin
                    paddle_count <= paddle_count + 1;
                    paddle_divider <= 0;
                end else begin
                    paddle_divider <= paddle_divider + 1;
                end
            end

            PADDLE_STATE_RELEASE: begin
                if (PDL_STROBE_n == TRUE) begin
                    paddle_state <= PADDLE_STATE_IDLE;
                end
            end

            default: begin
                paddle_state <= PADDLE_STATE_IDLE;
            end
        endcase
    end
end

endmodule
