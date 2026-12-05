`timescale 1ns/1ps
module mailbox_cdc_tb;
reg reset=0, phi0=0, spi_cs=1, spi_clk=0, spi_mosi=0;
reg [7:0] reg_wr_data=0;
reg reg_wr_pending_set=1, reg_rd_pending_clr=1, reg_kbd_pending_clr=1;
wire spi_miso, reg_wr_pending_state, reg_rd_pending_state, reg_kbd_pending_state;
wire [7:0] reg_rd_data, reg_paddle_0, reg_paddle_1, reg_paddle_2, reg_paddle_3;
wire [6:0] reg_kbd_data;
wire reg_sw0, reg_sw1, reg_sw2;
spi_iface dut (.*);
always #487 phi0 = ~phi0;
task tick;
    begin #17; spi_clk=1; #23; spi_clk=0; end
endtask
task preamble;
    integer i;
    begin spi_cs=1; for(i=0;i<5;i=i+1) tick; end
endtask
task exchange(input [4:0] sel, input [7:0] data, output [12:0] result);
    integer i;
    reg [12:0] frame;
    begin
        preamble; spi_cs=0; frame={sel,data}; result=0;
        for(i=12;i>=0;i=i-1) begin
            spi_mosi=frame[i]; #3; result={result[11:0],spi_miso}; tick;
        end
        spi_cs=1;
    end
endtask
task wait_cpu;
    begin repeat(3) @(negedge phi0); #1; end
endtask
task cpu_clear;
    begin @(posedge phi0); #1; reg_rd_pending_clr=0; reg_kbd_pending_clr=0;
        @(negedge phi0); #1; reg_rd_pending_clr=1; reg_kbd_pending_clr=1; end
endtask
task cpu_write(input [7:0] data);
    begin @(posedge phi0); #1;
        // Model a legal producer: the previous acknowledgement must have
        // reached the CPU domain before its payload register can change.
        if (reg_wr_pending_state !== 1'b0)
            $fatal(1, "testbench attempted CPU write while TX mailbox busy");
        reg_wr_data=data; reg_wr_pending_set=0;
        @(negedge phi0); #1; reg_wr_pending_set=1; end
endtask
task check(input condition, input [8*100-1:0] label);
    begin if(condition !== 1'b1) $fatal(1,"%0s",label); end
endtask
reg [12:0] response;
integer j;
initial begin
    #1; reset=1; #3; reset=0; wait_cpu; reset=1;
    cpu_clear;
    check(!reg_rd_pending_state && !reg_kbd_pending_state,"empty clear");
    exchange(1,8'hA5,response); exchange(1,8'h55,response);
    exchange(2,8'h41,response); exchange(2,8'h42,response);
    wait_cpu;
    check(reg_rd_pending_state && reg_rd_data==8'hA5,"RX held while full");
    check(reg_kbd_pending_state && reg_kbd_data==7'h41,"key held while full");
    cpu_clear; cpu_clear;
    check(!reg_rd_pending_state && !reg_kbd_pending_state,"stopped SPI acknowledgement");
    exchange(5,0,response); check(response[10:8]==0,"fresh status after idle");
    cpu_write(8'hB6); exchange(0,0,response);
    check(response==13'h1B6,"TX data and status");
    wait_cpu; check(!reg_wr_pending_state,"TX acknowledged");
    // Start empty, then publish while the frame is paused after edge five.
    preamble; spi_cs=0; spi_mosi=0;
    for(j=0;j<5;j=j+1) tick;
    cpu_write(8'hC7);
    for(j=0;j<8;j=j+1) tick;
    spi_cs=1; wait_cpu;
    check(reg_wr_pending_state,"late TX request not acknowledged");
    exchange(0,0,response); check(response==13'h1C7,"late TX byte preserved");
    // The SPI acknowledgement is not immediately visible to the CPU.
    wait_cpu; check(!reg_wr_pending_state,"late TX byte acknowledged in CPU domain");
    // Publish after the CS-high status snapshot, but before selector decode.
    preamble; spi_cs=0; spi_mosi=0;
    cpu_write(8'hD8);
    for(j=0;j<13;j=j+1) tick;
    spi_cs=1; wait_cpu;
    check(reg_wr_pending_state,"unadvertised TX request not acknowledged");
    exchange(0,0,response); check(response==13'h1D8,"unadvertised byte preserved");
    exchange(1,8'hFF,response); wait_cpu;
    check(reg_rd_pending_state,"RX before reset");
    reset=0; wait_cpu; reset=1;
    exchange(5,0,response); check(response[10:8]==0,"stopped-clock reset");
    exchange(1,8'h69,response); wait_cpu;
    check(reg_rd_pending_state && reg_rd_data==8'h69,"RX after reset");
    $display("PASS: mailbox CDC protocol"); $finish;
end
initial begin #200000; $fatal(1,"timeout"); end
endmodule
