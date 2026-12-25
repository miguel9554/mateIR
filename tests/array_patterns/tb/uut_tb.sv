module uut_tb(
    uut_if.master _if
);
    logic [31:0] lfsr = 32'hace1_2468;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1 _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (300) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr));
        _if.a <= lfsr[7:0];
        _if.b <= lfsr[15:8];
        _if.c <= lfsr[16];
    end
endmodule
