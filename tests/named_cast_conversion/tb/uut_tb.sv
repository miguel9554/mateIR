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
            _if.u8 <= '0;
            _if.s8 <= '0;
            _if.u2 <= '0;
            _if.s2 <= '0;
            _if.u16 <= '0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.u8 <= lfsr[0 +: 8];
            _if.s8 <= lfsr[5 +: 8];
            _if.u2 <= lfsr[10 +: 2];
            _if.s2 <= lfsr[15 +: 2];
            _if.u16 <= lfsr[4 +: 16];
        end
    end
endmodule
