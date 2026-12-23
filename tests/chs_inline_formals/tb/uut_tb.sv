module uut_tb(
    uut_if.master _if
);
    logic [31:0] lfsr = 32'h3972_45ab;
    int cycles = 0;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    always @(posedge _if.clk) begin
        lfsr <= {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
        _if.a <= lfsr[7:0];
        _if.b <= lfsr[19:12];
        _if.sel <= lfsr[31];
        cycles <= cycles + 1;
        if (cycles == 300) $finish;
    end
endmodule
