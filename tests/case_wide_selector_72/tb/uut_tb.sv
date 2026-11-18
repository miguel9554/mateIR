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
        _if.hi <= '0;
        _if.lo <= '0;
        _if.d <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.hi <= r[2:0] == 3'd0 ? r[47:40] : 8'h00;
                _if.lo <= r[5:3] == 3'd0 ? 64'd5 : r[5:3] == 3'd1 ? 64'hFFFF_FFFF_FFFF_FFFF : r[5:3] == 3'd2 ? 64'h8000_0000_0000_0000 : r[5:3] == 3'd3 ? 64'h8000_0000_0000_0001 : r[5:3] == 3'd4 ? 64'd7 : {r[31:0], r[63:32]};
                _if.d <= r[15:8];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
