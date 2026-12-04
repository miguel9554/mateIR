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

    always @(posedge _if.clk) begin
        logic [15:0] lfsr;

        lfsr = 16'hACE1;
        _if.d <= 1'b0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (200) begin
            lfsr = {lfsr[14:0], lfsr[15] ^ lfsr[13] ^ lfsr[12] ^ lfsr[10]};
            @(posedge _if.clk) _if.d <= lfsr[0];
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
