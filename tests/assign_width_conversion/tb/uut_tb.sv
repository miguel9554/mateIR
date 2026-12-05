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
        logic [31:0] lfsr;

        lfsr = 32'hACE1_2468;
        _if.in  <= '0;
        _if.ua8 <= '0;
        _if.sa8 <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        // corner values: sign bit set and clear, every in[33:32] pattern
        @(posedge _if.clk) begin _if.in <= 34'h0_0000_0000; _if.ua8 <= 8'h00; _if.sa8 <= 8'h00; end
        @(posedge _if.clk) begin _if.in <= 34'h1_0000_0000; _if.ua8 <= 8'h80; _if.sa8 <= 8'h80; end
        @(posedge _if.clk) begin _if.in <= 34'h2_0000_0000; _if.ua8 <= 8'h7F; _if.sa8 <= 8'h7F; end
        @(posedge _if.clk) begin _if.in <= 34'h3_FFFF_FFFF; _if.ua8 <= 8'hFF; _if.sa8 <= 8'hFF; end

        repeat (200) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.in  <= {lfsr[1:0], ~lfsr[31:0]};
                _if.ua8 <= lfsr[15:8];
                _if.sa8 <= lfsr[23:16];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
