// Drives stimulus only; Verilator vs DPI model comparison does the checking.
module uut_tb(
    uut_if.master _if
);

    initial _if.clk = 1'b0;
    always #5 _if.clk = ~_if.clk;

    // Async reset: start unasserted so Verilator sees the 1->0 edge.
    initial begin
        _if.rst_n = 1'b1;
        #1  _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (300) @(posedge _if.clk);
        $finish;
    end

    // Walk a multiplicative sequence so every din bit toggles in many patterns.
    initial _if.din = 8'h01;
    always @(posedge _if.clk) begin
        _if.din <= _if.din * 8'd37 + 8'd11;
    end

endmodule
