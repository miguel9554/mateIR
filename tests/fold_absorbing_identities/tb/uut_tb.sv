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

    // Async input: toggles at times unrelated to the clock.
    initial begin
        _if.as = 1'b0;
        forever #7ns _if.as = ~_if.as;
    end

    always @(posedge _if.clk) begin
        logic [39:0] lfsr;

        lfsr = 40'hACE1_5A5A_3C;
        _if.a8  <= 8'h00;
        _if.a40 <= 40'h0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (200) begin
            lfsr = {lfsr[38:0], lfsr[39] ^ lfsr[37] ^ lfsr[20] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.a8  <= lfsr[7:0];
                _if.a40 <= lfsr;
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
