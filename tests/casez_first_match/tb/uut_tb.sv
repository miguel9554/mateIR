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
        _if.op <= '0;
        _if.n4 <= '0;
        _if.d <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.op <= r[1:0] == 2'd0 ? 8'h13 : r[1:0] == 2'd1 ? {r[23:21], 5'b1_0011} : r[31:24];
                _if.n4 <= r[35:32];
                _if.d <= r[15:8];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
