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

    // Stimulus only: random selectors and data from an LFSR.
    always @(posedge _if.clk) begin
        logic [31:0] lfsr;

        lfsr = 32'h1D87_2C35;
        _if.sel <= '0; _if.sub <= '0; _if.en <= '0; _if.d <= '0; _if.w <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (800) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.sel <= lfsr[1:0];
                _if.sub <= lfsr[5:4];
                _if.en  <= lfsr[9];
                _if.d   <= lfsr[15:12];
                _if.w   <= lfsr[27:20];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
