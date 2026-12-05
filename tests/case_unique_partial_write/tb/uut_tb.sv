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

    // Stimulus only: sel is driven over 0 and 1 only (the items), never the no-match values.
    always @(posedge _if.clk) begin
        logic [31:0] lfsr;

        lfsr = 32'h1D87_2C35;
        _if.sel <= '0; _if.a <= '0; _if.b <= '0; _if.hi <= '0; _if.lo <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (400) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.sel <= {1'b0, lfsr[0]};
                _if.a   <= lfsr[3];
                _if.b   <= lfsr[7];
                _if.hi  <= lfsr[15:12];
                _if.lo  <= lfsr[27:24];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
