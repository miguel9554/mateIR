// APPROVED EXCEPTION to the testcase-rules driving rules: this TB closes a
// combinational feedback loop through the DUT boundary
// (gpio[0] -> irq_ack -> irq_pend) with a continuous assign, because the point
// of the test is that the DPI wrapper's comb processes (gpio group, irq_pend
// group) do not form a loop of their own: it must build without UNOPTFLAT.
// auto_ack is the only TB-driven term of irq_ack and is driven synchronously.
module uut_tb(
    uut_if.master _if
);
    logic auto_ack;

    initial begin
        _if.clk = 1'b0;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1 _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    always #5 _if.clk = ~_if.clk;

    assign _if.irq_ack = _if.gpio[0] & auto_ack;

    initial auto_ack = 1'b0;

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            _if.din  <= 8'h00;
            auto_ack <= 1'b0;
        end else begin
            _if.din  <= _if.din + 8'h1d;
            auto_ack <= ~auto_ack;
        end
    end

    initial begin
        repeat (60) @(posedge _if.clk);
        $finish();
    end
endmodule
