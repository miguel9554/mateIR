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
        // A second pulse mid-run re-applies the wide reset values after writes.
        #100us _if.rst_n = 1'b0;
        #20ns  _if.rst_n = 1'b1;
    end

    // Stimulus only: random byte index and data from an LFSR.
    always @(posedge _if.clk) begin
        logic [31:0] lfsr;

        lfsr = 32'h5EED_1234;
        _if.a <= '0; _if.d <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (20000) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.a <= lfsr[4:0];
                _if.d <= lfsr[23:16];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
