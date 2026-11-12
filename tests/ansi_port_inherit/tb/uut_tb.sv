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
        repeat (200) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'hACE1_2468;
            _if.a <= 4'h0;
            _if.b <= 4'h0;
            _if.c <= 4'h0;
            _if.d <= 8'h00;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.a <= lfsr[3:0];
            _if.b <= lfsr[11:8];
            _if.c <= lfsr[19:16];
            _if.d <= lfsr[31:24];
        end
    end
endmodule
