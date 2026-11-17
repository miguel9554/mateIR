module uut_tb(
    uut_if.master _if
);
    logic [31:0] lfsr;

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
        repeat (400) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'hACE1_2468;
            _if.a <= '0;
            _if.b <= '0;
            _if.i4 <= '0;
            _if.i3 <= '0;
            _if.i2 <= '0;
            _if.j2 <= '0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.a <= lfsr[0 +: 8];
            _if.b <= lfsr[5 +: 8];
            _if.i4 <= lfsr[10 +: 4];
            _if.i3 <= lfsr[15 +: 3];
            _if.i2 <= lfsr[20 +: 2];
            _if.j2 <= lfsr[25 +: 2];
        end
    end
endmodule
