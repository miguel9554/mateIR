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
        repeat (300) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'h1BAD_C0DE;
            _if.sel <= 1'b0;
            _if.a   <= 3'h0;
            _if.b   <= 5'h0;
            _if.u4  <= 4'h0;
            _if.s4  <= 4'h0;
            _if.a8  <= 8'h0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.sel <= lfsr[0];
            _if.a   <= lfsr[3:1];
            _if.b   <= lfsr[8:4];
            _if.u4  <= lfsr[12:9];
            _if.s4  <= lfsr[16:13];
            _if.a8  <= lfsr[24:17];
        end
    end
endmodule
