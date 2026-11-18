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
        _if.a <= '0;
        _if.b <= '0;
        _if.d <= '0;
        _if.e <= '0;
        _if.f <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.a <= r[23:16];
                _if.b <= r[1:0] == 2'd0 ? {r[43:40], 8'h03} : r[1:0] == 2'd1 ? {r[43:40], 4'h5, r[47:44]} : r[59:48];
                _if.d <= r[15:8];
                _if.e <= {r[5:4], r[63:6], r[1:0] == 2'd0 ? 6'h00 : r[11:6]};
                _if.f <= {r[63:40], r[1:0] == 2'd1 ? 16'h0004 : r[39:24]};
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
