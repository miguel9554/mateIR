module uut_tb(
    uut_if.master _if
);
    logic [31:0] lfsr;
    wire [127:0] wide = {lfsr, {lfsr[15:0], lfsr[31:16]} ^ 32'h5A5A_C3C3, ~lfsr, lfsr ^ 32'h1234_5678};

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
            lfsr <= 32'hACE1_2468;
            _if.in <= 128'h0;
            _if.i <= 0;
            _if.j_raw <= 0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(tb_pkg::next_lfsr(tb_pkg::next_lfsr(lfsr)));
            _if.in <= wide[127:0];
            _if.i <= lfsr[9:8];
            _if.j_raw <= lfsr[21:20];
        end
    end
endmodule
