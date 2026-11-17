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
        _if.a8 <= '0; _if.b8 <= '0; _if.c9 <= '0; _if.sa4 <= '0; _if.sb4 <= '0; _if.sa8 <= '0;
        _if.s3 <= '0; _if.i4 <= '0; _if.j4 <= '0; _if.v <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        // corner values: carries, sign bits, shifts of the top bit, index wrap
        @(posedge _if.clk) begin _if.a8 <= 8'h80; _if.b8 <= 8'h80; _if.c9 <= 9'h000; _if.sa4 <= 4'h8; _if.sb4 <= 4'h8; _if.sa8 <= 8'h80; _if.s3 <= 3'd1; _if.i4 <= 4'h8; _if.j4 <= 4'h9; _if.v <= 32'hA5A5_5A5A; end
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'h01; _if.c9 <= 9'h1FF; _if.sa4 <= 4'hC; _if.sb4 <= 4'h7; _if.sa8 <= 8'hFF; _if.s3 <= 3'd7; _if.i4 <= 4'hF; _if.j4 <= 4'hF; _if.v <= 32'hFFFF_FFFF; end
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'hFF; _if.c9 <= 9'h100; _if.sa4 <= 4'h8; _if.sb4 <= 4'h8; _if.sa8 <= 8'h7F; _if.s3 <= 3'd4; _if.i4 <= 4'h1; _if.j4 <= 4'h2; _if.v <= 32'h0000_0001; end
        @(posedge _if.clk) begin _if.a8 <= 8'h00; _if.b8 <= 8'h00; _if.c9 <= 9'h000; _if.sa4 <= 4'h0; _if.sb4 <= 4'h0; _if.sa8 <= 8'h00; _if.s3 <= 3'd0; _if.i4 <= 4'h0; _if.j4 <= 4'h0; _if.v <= 32'h8000_0000; end

        repeat (400) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.a8  <= lfsr[7:0];
                _if.b8  <= lfsr[15:8];
                _if.c9  <= lfsr[24:16];
                _if.sa4 <= lfsr[3:0];
                _if.sb4 <= lfsr[19:16];
                _if.sa8 <= lfsr[31:24];
                _if.s3  <= lfsr[6:4];
                _if.i4  <= lfsr[11:8];
                _if.j4  <= lfsr[23:20];
                _if.v   <= {lfsr[15:0], lfsr[31:16]};
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
