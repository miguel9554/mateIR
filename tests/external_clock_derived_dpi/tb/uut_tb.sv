// Drives stimulus only; Verilator vs DPI model comparison does the checking.
module uut_tb(
    uut_if.master _if
);
    tb_pkg::lfsr#(64) rng = new(64'h5EED_D3A1_0000_0003);

    initial _if.clk_i = 1'b0;
    always #5 _if.clk_i = ~_if.clk_i;

    // Async reset: start unasserted so Verilator sees the 1->0 edge.
    initial begin
        _if.rst_n = 1'b1;
        #1  _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (400) @(posedge _if.clk_i);
        $finish;
    end

    // Synchronous stimulus (NBA), all from the ungated clock.
    always @(posedge _if.clk_i) begin
        logic [63:0] draw;
        draw = rng.get_next();
        _if.en_a <= draw[3] | draw[4];
        _if.en_b <= draw[9] | draw[10];
    end
endmodule
