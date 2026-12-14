module uut_tb(
    uut_if.master _if
);
    tb_pkg::lfsr#(64) rng = new(64'had7c_7e24_482d_91ee);

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    initial begin
        repeat (300) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk)
        _if.din <= 16'(rng.get_next());
endmodule
