// Drives stimulus only; Verilator vs DPI model comparison does the checking.
module uut_tb(
    uut_if.master _if
);
    tb_pkg::lfsr#(64) rng = new(64'h5EED_C10C_0000_0001);

    initial _if.clk = 1'b0;
    always #5 _if.clk = ~_if.clk;

    // Async reset: start unasserted so Verilator sees the 1->0 edge.
    initial begin
        _if.rst_n = 1'b1;
        #1  _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (400) @(posedge _if.clk);
        $finish;
    end

    // Synchronous stimulus (NBA). Inputs of a gated-clock domain are driven from
    // the ungated clock: its edge coincides with the gated edge, and the
    // NBA-delayed value is stable at the sampling edge.
    always @(posedge _if.clk) begin
        logic [63:0] draw;
        draw = rng.get_next();
        _if.en <= draw[3] | draw[4];
        _if.d  <= draw[8];
        _if.dp <= draw[9];
        _if.dn <= draw[10];
    end
endmodule
