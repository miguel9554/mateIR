module uut_tb(
    uut_if.master _if
);

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns  _if.rst_n = 1'b0;
        #21ns _if.rst_n = 1'b1;
    end

    // Stimulus only: inputs from an LFSR.
    always @(posedge _if.clk) begin
        logic [63:0] lfsr;
        logic [63:0] r;

        lfsr = 64'h1D87_2C35_9E3B_4F11;
        _if.sel2 <= '0;
        _if.sel3 <= '0;
        _if.a <= '0;
        _if.b <= '0;
        _if.c <= '0;
        _if.d <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.sel2 <= r[1:0];
                _if.sel3 <= r[4:2];
                _if.a <= r[15:8];
                _if.b <= r[23:16];
                _if.c <= r[31:24];
                _if.d <= r[39:32];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
