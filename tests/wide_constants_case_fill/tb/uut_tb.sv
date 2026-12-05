// Drives stimulus only; Verilator vs DPI model comparison does the checking.
module uut_tb(
    uut_if.master _if
);

    initial _if.clk = 1'b0;
    always #5 _if.clk = ~_if.clk;

    // Reset unasserted first so the declaration initial values are observable, then the
    // async reset is applied twice (each with a real 1->0 edge).
    initial begin
        _if.rst_n = 1'b1;
        #33  _if.rst_n = 1'b0;
        #20  _if.rst_n = 1'b1;
        #600 _if.rst_n = 1'b0;
        #20  _if.rst_n = 1'b1;
    end

    initial begin
        repeat (200) @(posedge _if.clk);
        $finish;
    end

    // Sweep every din value.
    initial _if.din = 7'd0;
    always @(posedge _if.clk) begin
        _if.din <= _if.din + 7'd1;
    end

endmodule
