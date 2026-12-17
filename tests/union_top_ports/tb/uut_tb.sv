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
            lfsr <= 32'h1BAD_C0DE;
            _if.narrow_i.raw <= '0;
            _if.record_i <= '0;
            _if.wide_i.raw <= '0;
            _if.pair_i <= '0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.narrow_i.raw <= lfsr[12:0];
            _if.record_i.valid <= lfsr[13];
            _if.record_i.payload.raw <= lfsr[26:14];
            _if.wide_i.raw <= {lfsr[5:0], lfsr, tb_pkg::next_lfsr(lfsr)};
            _if.pair_i[0].raw <= lfsr[25:13];
            _if.pair_i[1].raw <= {lfsr[5:0], lfsr[31:25]};
        end
    end
endmodule
