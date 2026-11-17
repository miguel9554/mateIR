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
        _if.a8 <= '0; _if.b8 <= '0; _if.sa4 <= '0; _if.d4 <= '0; _if.d2 <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        // corners: 0x80 + 0x80 carry, sign bits, all-ones, 4-bit truncation (0xAB -> 0x0B)
        @(posedge _if.clk) begin _if.a8 <= 8'h80; _if.b8 <= 8'h80; _if.sa4 <= 4'hF; _if.d4 <= 4'hF; _if.d2 <= 2'd3; end
        @(posedge _if.clk) begin _if.a8 <= 8'hAB; _if.b8 <= 8'h00; _if.sa4 <= 4'h8; _if.d4 <= 4'h8; _if.d2 <= 2'd2; end
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'h01; _if.sa4 <= 4'h7; _if.d4 <= 4'h7; _if.d2 <= 2'd1; end
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'hFF; _if.sa4 <= 4'h0; _if.d4 <= 4'h0; _if.d2 <= 2'd0; end
        @(posedge _if.clk) begin _if.a8 <= 8'h00; _if.b8 <= 8'h01; _if.sa4 <= 4'hC; _if.d4 <= 4'h5; _if.d2 <= 2'd3; end
        @(posedge _if.clk) begin _if.a8 <= 8'h7F; _if.b8 <= 8'h81; _if.sa4 <= 4'h1; _if.d4 <= 4'hA; _if.d2 <= 2'd2; end

        repeat (600) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.a8  <= lfsr[7:0];
                _if.b8  <= lfsr[15:8];
                _if.sa4 <= lfsr[19:16];
                _if.d4  <= lfsr[23:20];
                _if.d2  <= lfsr[25:24];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
