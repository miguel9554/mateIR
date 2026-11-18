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
        _if.raw <= '0;
        _if.idx <= '0;
        _if.m <= '0;
        _if.d <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.raw <= r[2:0] == 3'd0 ? 30'd0 : r[2:0] == 3'd1 ? (30'd1 << r[36:32]) : r[61:32];
                _if.idx <= r[44:40];
                _if.m <= r[51:48];
                _if.d <= r[15:8];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
