`timescale 1ns/1ps

module mailbox_cdc_tb;
    localparam real CLK_PERIOD_NS = 69.841279;
    reg CLK_14M = 1'b0;
    wire PHI_0;
    wire PH3;
    reg reset = 1'b0;

    reg spi_cs = 1'b1;
    reg spi_clk = 1'b0;
    reg spi_mosi = 1'b0;
    wire spi_miso;

    reg [7:0] reg_wr_data = 8'hA5;
    wire [7:0] reg_rd_data;
    wire [6:0] reg_kbd_data;
    wire [7:0] reg_paddle_0, reg_paddle_1, reg_paddle_2, reg_paddle_3;
    wire reg_sw0, reg_sw1, reg_sw2;
    reg reg_wr_pending_set = 1'b1;
    reg reg_rd_pending_clr = 1'b1;
    reg reg_kbd_pending_clr = 1'b1;
    wire reg_wr_pending_state, reg_rd_pending_state, reg_kbd_pending_state;
    reg PDL_STROBE_n = 1'b1;
    wire PDL0, PDL1, PDL2, PDL3;

    integer checks = 0;
    integer phase;
    integer extra_edges = 0;
    reg [12:0] response;

    always #(CLK_PERIOD_NS / 2.0) CLK_14M = ~CLK_14M;

    clock_block u_clock_block (.CLK_14M(CLK_14M), .PHI_0(PHI_0), .PH3(PH3));
    spi_iface dut (
        .reset(reset), .CLK_14M(CLK_14M), .phi0(PHI_0),
        .spi_cs(spi_cs), .spi_clk(spi_clk), .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        .reg_wr_data(reg_wr_data), .reg_rd_data(reg_rd_data), .reg_kbd_data(reg_kbd_data),
        .reg_paddle_0(reg_paddle_0), .reg_paddle_1(reg_paddle_1),
        .reg_paddle_2(reg_paddle_2), .reg_paddle_3(reg_paddle_3),
        .reg_sw0(reg_sw0), .reg_sw1(reg_sw1), .reg_sw2(reg_sw2),
        .reg_wr_pending_set(reg_wr_pending_set),
        .reg_rd_pending_clr(reg_rd_pending_clr),
        .reg_kbd_pending_clr(reg_kbd_pending_clr),
        .reg_wr_pending_state(reg_wr_pending_state),
        .reg_rd_pending_state(reg_rd_pending_state),
        .reg_kbd_pending_state(reg_kbd_pending_state)
    );
    paddle_block u_paddle_block (
        .CLK_14M(CLK_14M), .PHI_0(PHI_0), .RESET(reset),
        .PDL_STROBE_n(PDL_STROBE_n),
        .PDL_VALUE_0(reg_paddle_0), .PDL_VALUE_1(reg_paddle_1),
        .PDL_VALUE_2(reg_paddle_2), .PDL_VALUE_3(reg_paddle_3),
        .PDL0(PDL0), .PDL1(PDL1), .PDL2(PDL2), .PDL3(PDL3)
    );

    task automatic wait_cycles(input integer count);
        integer n;
        begin
            for (n = 0; n < count; n = n + 1) begin
                @(posedge CLK_14M);
                #1;
            end
        end
    endtask

    // Run the complete existing wire sequence. SPI transition phase is swept
    // in 1 ns steps across the nominal 69.841279 ns oscillator period.
    task automatic send_frame(
        input [4:0] selector,
        input [7:0] payload,
        input integer half_ticks,
        input integer phase_ns,
        output reg [12:0] rx_miso
    );
        integer n;
        begin
            spi_cs = 1'b1;
            spi_clk = 1'b0;
            spi_mosi = 1'b0;
            @(negedge CLK_14M);
            #(phase_ns);
            repeat (5) begin
                spi_clk = 1'b1;
                #(half_ticks * CLK_PERIOD_NS);
                spi_clk = 1'b0;
                #(half_ticks * CLK_PERIOD_NS);
            end
            spi_cs = 1'b0;
            #(half_ticks * CLK_PERIOD_NS); // CS setup before the first sampled edge.

            rx_miso = 13'd0;
            for (n = 12; n >= 0; n = n - 1) begin
                if (n >= 8)
                    spi_mosi = selector[n - 8];
                else
                    spi_mosi = payload[n];
                #(half_ticks * CLK_PERIOD_NS); // MOSI setup; master samples MISO in low phase.
                rx_miso = {rx_miso[11:0], spi_miso};
                spi_clk = 1'b1;
                #(half_ticks * CLK_PERIOD_NS); // MOSI hold and synchronized edge processing.
                spi_clk = 1'b0;
            end
            repeat (extra_edges) begin
                spi_mosi = 1'b0;
                #(half_ticks * CLK_PERIOD_NS);
                spi_clk = 1'b1;
                #(half_ticks * CLK_PERIOD_NS);
                spi_clk = 1'b0;
            end
            #(half_ticks * CLK_PERIOD_NS);
            spi_cs = 1'b1;
            #(half_ticks * CLK_PERIOD_NS); // CS hold after final clock.
        end
    endtask

    task automatic check(input bit condition, input string message);
        begin
            checks = checks + 1;
            if (!condition)
                $fatal(1, "FAIL: %0s", message);
        end
    endtask

    task automatic request_wr_byte;
        begin
            // The CPU presents the write request during low PHI_0, holds it
            // through the high-phase capture, and releases it after the next
            // low-phase commit has had one CLK_14M edge to run.
            @(negedge PHI_0);
            #1;
            reg_wr_pending_set = 1'b0;
            @(posedge PHI_0);
            @(negedge PHI_0);
            @(posedge CLK_14M);
            #1 reg_wr_pending_set = 1'b1;
            wait_cycles(4);
        end
    endtask

    task automatic clear_rd_pending;
        begin
            @(negedge PHI_0);
            #1;
            reg_rd_pending_clr = 1'b0;
            @(posedge PHI_0);
            @(negedge PHI_0);
            @(posedge CLK_14M);
            #1 reg_rd_pending_clr = 1'b1;
            wait_cycles(4);
        end
    endtask

    task automatic clear_kbd_pending;
        begin
            @(negedge PHI_0);
            #1;
            reg_kbd_pending_clr = 1'b0;
            @(posedge PHI_0);
            @(negedge PHI_0);
            @(posedge CLK_14M);
            #1 reg_kbd_pending_clr = 1'b1;
            wait_cycles(4);
        end
    endtask

    // Complete selector 3 on the same CLK_14M edge that accepts a C070
    // paddle trigger. The measurement must snapshot the old published value;
    // the newly received value becomes visible after the later PHI_0 fall.
    task automatic collide_paddle_update;
        integer n;
        begin
            spi_cs = 1'b1;
            spi_clk = 1'b0;
            spi_mosi = 1'b0;
            repeat (5) begin
                spi_clk = 1'b1; #(6 * CLK_PERIOD_NS);
                spi_clk = 1'b0; #(6 * CLK_PERIOD_NS);
            end
            spi_cs = 1'b0;
            #(6 * CLK_PERIOD_NS);
            for (n = 12; n >= 1; n = n - 1) begin
                if (n >= 8)
                    spi_mosi = ((5'd3 >> (n - 8)) & 5'b00001) != 0;
                else
                    spi_mosi = ((8'h02 >> n) & 8'h01) != 0;
                #(6 * CLK_PERIOD_NS); spi_clk = 1'b1;
                #(6 * CLK_PERIOD_NS); spi_clk = 1'b0;
            end
            spi_mosi = 1'b0; // selector 3 payload bit zero.
            #(6 * CLK_PERIOD_NS);
            @(negedge PHI_0);
            PDL_STROBE_n = 1'b0;
            repeat (5) begin @(posedge CLK_14M); #1; end
            spi_clk = 1'b1; // synchronized edge and paddle trigger coincide.
            repeat (3) begin @(posedge CLK_14M); #1; end
            PDL_STROBE_n = 1'b1;
            check(PDL0 && u_paddle_block.paddle_value_0 === 8'h34,
                  "simultaneous frame completion snapshots the old paddle value");
            repeat (6) begin @(posedge CLK_14M); #1; end
            spi_clk = 1'b0;
            #(6 * CLK_PERIOD_NS);
            spi_cs = 1'b1;
            #(6 * CLK_PERIOD_NS);
            wait_cycles(30);
            check(reg_paddle_0 === 8'h02,
                  "colliding SPI paddle update publishes coherently afterward");
        end
    endtask

    initial begin
        wait_cycles(32);
        reset = 1'b1;
        wait_cycles(12);
        check(PHI_0 === 1'b0 || PHI_0 === 1'b1, "generated PHI_0 is running");
        check(reg_paddle_0 === 8'd128 && reg_paddle_1 === 8'd200 &&
              reg_paddle_2 === 8'd70 && reg_paddle_3 === 8'd90,
              "reset paddle defaults");

        // Host transaction rate and all relative asynchronous phases. Each
        // half-period is six CLK_14M ticks (current host is 6/7 ticks).
        request_wr_byte();
        check(reg_wr_pending_state === 1'b1, "CPU->controller request becomes pending");
        for (phase = 0; phase < 70; phase = phase + 1) begin
            send_frame(5'd0, 8'h00, 6, phase, response);
            wait_cycles(30);
            check(response[7:0] === reg_wr_data,
                  "selector 0 returns the advertised byte at every input phase");
            check(reg_wr_pending_state === 1'b0,
                  "selector 0 acknowledges exactly the advertised byte");
            if (phase != 69) begin
                // Re-advertise the same byte for the next phase case.
                request_wr_byte();
            end
        end

        extra_edges = 5; // optional legacy edge plus ignored overflow clocks.
        send_frame(5'd1, 8'hA5, 6, 3, response);
        extra_edges = 0;
        wait_cycles(30);
        check(reg_rd_pending_state === 1'b1 && reg_rd_data === 8'hA5,
              "selector 1 publishes one complete controller byte");
        send_frame(5'd1, 8'h5A, 6, 7, response);
        wait_cycles(20);
        check(reg_rd_pending_state === 1'b1 && reg_rd_data === 8'hA5,
              "full RX mailbox rejects overwrite");
        clear_rd_pending();
        check(reg_rd_pending_state === 1'b0, "CPU clears RX mailbox exactly once");
        send_frame(5'd1, 8'h5A, 6, 1, response);
        wait_cycles(30);
        check(reg_rd_pending_state === 1'b1 && reg_rd_data === 8'h5A,
              "RX mailbox accepts next byte after acknowledgement");
        clear_rd_pending();

        send_frame(5'd2, 8'h65, 6, 4, response);
        wait_cycles(30);
        check(reg_kbd_pending_state === 1'b1 && reg_kbd_data === 7'h65,
              "selector 2 publishes a seven-bit key");
        send_frame(5'd2, 8'h12, 6, 8, response);
        wait_cycles(20);
        check(reg_kbd_pending_state === 1'b1 && reg_kbd_data === 7'h65,
              "full keyboard mailbox rejects overwrite");
        clear_kbd_pending();
        check(reg_kbd_pending_state === 1'b0, "CPU clears keyboard mailbox once");

        // Controller values stage on frame completion and publish during
        // CPU low phase. Include all assigned selectors and the button word.
        send_frame(5'd3, 8'h34, 6, 2, response);
        send_frame(5'd4, 8'h56, 6, 5, response);
        send_frame(5'd6, 8'h78, 6, 0, response);
        send_frame(5'd7, 8'h9A, 6, 9, response);
        send_frame(5'd8, 8'h05, 6, 6, response);
        wait_cycles(30);
        check(reg_paddle_0 === 8'h34 && reg_paddle_1 === 8'h56 &&
              reg_paddle_2 === 8'h78 && reg_paddle_3 === 8'h9A,
              "all paddle selectors publish coherent bytes");
        check(reg_sw0 === 1'b1 && reg_sw1 === 1'b0 && reg_sw2 === 1'b1,
              "button selector publishes all bits together");

        collide_paddle_update();
        wait_cycles(50000); // let the old snapshot complete and release.
        PDL_STROBE_n = 1'b0;
        @(posedge PHI_0);
        @(posedge CLK_14M);
        #1;
        check(PDL0 && u_paddle_block.paddle_value_0 === 8'h02,
              "next accepted trigger uses the newly published paddle value");
        PDL_STROBE_n = 1'b1;
        phase = 0;
        while (PDL0) begin
            phase = phase + 1;
            @(posedge CLK_14M);
            #1;
        end
        check(phase == (13 * 2 + 1) * 14,
              "next measurement uses the new value's exact calibrated width");
        wait_cycles(50000);

        // Qualified fastest supported external clock: both phases are three
        // oscillator cycles. This is the documented 2.386 MHz ceiling.
        send_frame(5'd8, 8'h02, 3, 0, response);
        wait_cycles(30);
        check(reg_sw0 === 1'b0 && reg_sw1 === 1'b1 && reg_sw2 === 1'b0,
              "minimum-qualified six-tick SPI period is received");

        // Aborted 12-edge frame must not publish. CS deassertion cancels it.
        spi_cs = 1'b1;
        spi_clk = 1'b0;
        repeat (5) begin
            spi_clk = 1'b1; #(6 * CLK_PERIOD_NS);
            spi_clk = 1'b0; #(6 * CLK_PERIOD_NS);
        end
        spi_cs = 1'b0;
        #(6 * CLK_PERIOD_NS);
        for (phase = 12; phase >= 1; phase = phase - 1) begin
            spi_mosi = (phase > 8) ? 1'b0 : (((8'h11 >> (phase - 1)) & 8'h01) != 0);
            #(6 * CLK_PERIOD_NS); spi_clk = 1'b1;
            #(6 * CLK_PERIOD_NS); spi_clk = 1'b0;
        end
        #(6 * CLK_PERIOD_NS); spi_cs = 1'b1;
        #(12 * CLK_PERIOD_NS);
        check(reg_rd_pending_state === 1'b0 && reg_rd_data === 8'h5A,
              "CS abort before edge 13 has no mailbox side effect");

        // Reset while SCLK is stopped high and CS is asserted must complete
        // entirely from CLK_14M. Release while still in the partial frame is
        // disarmed until a synchronized CS-high/SCLK-low idle interval.
        spi_cs = 1'b0;
        spi_clk = 1'b1;
        wait_cycles(2);
        reset = 1'b0;
        wait_cycles(32);
        check(reg_sw0 === 1'b0 && reg_sw1 === 1'b0 && reg_sw2 === 1'b0,
              "stopped-high-SCLK reset clears SPI payloads");
        reset = 1'b1;
        wait_cycles(12);
        check(reg_wr_pending_state === 1'b0 && reg_rd_pending_state === 1'b0 &&
              reg_kbd_pending_state === 1'b0,
              "reset clears mailbox toggles with SCLK stopped");
        spi_clk = 1'b0;
        wait_cycles(4);
        spi_cs = 1'b1;
        wait_cycles(8);
        check(reg_paddle_0 === 8'd128 && reg_paddle_1 === 8'd200 &&
              reg_paddle_2 === 8'd70 && reg_paddle_3 === 8'd90,
              "reset restores paddle defaults");

        // A second reset with SCLK stopped low also progresses without SCLK.
        reset = 1'b0;
        wait_cycles(32);
        reset = 1'b1;
        wait_cycles(12);
        check(reg_sw0 === 1'b0 && reg_sw1 === 1'b0 && reg_sw2 === 1'b0,
              "stopped-low-SCLK reset release works");

        $display("PASS: %0d mailbox/SPI checks", checks);
        $finish;
    end

    initial begin
        #200000000;
        $fatal(1, "FAIL: mailbox_cdc_tb timeout");
    end
endmodule
