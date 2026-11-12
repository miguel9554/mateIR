module uut_tb(
    uut_if.master _if
);
    // initial values
    initial begin
        _if.clk = 0;
    end

    // Clock gen
    always begin
        #5 _if.clk = ~_if.clk;
    end

    // async reset: start unasserted, then assert, then release
    initial begin
        _if.rst_n = 1'b1;
        #1 _if.rst_n = 1'b0;
        #17 _if.rst_n = 1'b1;
    end

    // synchronous stimulus
    logic [31:0] lfsr;
    initial lfsr = 32'd2024;

    always @(posedge _if.clk) begin
        logic [31:0] n1, n2;
        n1 = tb_pkg::next_lfsr(lfsr);
        n2 = tb_pkg::next_lfsr(n1);
        _if.en  <= n1[7:0];
        _if.d_i <= n2;
        lfsr <= n2;
    end

    // finish sim
    initial begin
        repeat (400) @(posedge _if.clk);
        $finish();
    end

endmodule
