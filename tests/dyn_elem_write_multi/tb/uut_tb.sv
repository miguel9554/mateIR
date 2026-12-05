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
        repeat (1500) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'hACE1_2468;
            _if.in <= 64'h0;
            _if.kn <= 4'h0;
            _if.ki <= 32'h0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.in <= {lfsr, ~lfsr[15:0], lfsr[31:16]} ^ {tb_pkg::next_lfsr(lfsr), lfsr};
            _if.kn <= lfsr[19:16] > 4'd9 ? lfsr[19:16] - 4'd8 : lfsr[19:16];
            _if.ki <= $signed({28'd0, lfsr[27:24] > 4'd11 ? lfsr[27:24] - 4'd4 : lfsr[27:24]}) - 32'sd2;
        end
    end
endmodule
