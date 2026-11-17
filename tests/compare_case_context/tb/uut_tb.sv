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
        _if.sa4 <= '0; _if.ua4 <= '0; _if.a4 <= '0; _if.sb8 <= '0; _if.a8 <= '0; _if.b8 <= '0;
        _if.ub8 <= '0; _if.c9 <= '0; _if.x2 <= '0; _if.a16 <= '0; _if.b16 <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        // corner values: sign bits, carries out of the 8-bit sum, all-ones, enum codes
        @(posedge _if.clk) begin _if.sa4 <= 4'hF; _if.ua4 <= 4'hF; _if.a4 <= 4'h0; _if.sb8 <= 8'hFF; _if.a8 <= 8'h80; _if.b8 <= 8'h80; _if.ub8 <= 8'h0F; _if.c9 <= 9'h0FF; _if.x2 <= 2'd2; end
        @(posedge _if.clk) begin _if.sa4 <= 4'hF; _if.ua4 <= 4'hF; _if.a4 <= 4'hF; _if.sb8 <= 8'h80; _if.a8 <= 8'hFF; _if.b8 <= 8'h00; _if.ub8 <= 8'hFF; _if.c9 <= 9'h1FF; _if.x2 <= 2'd3; end
        @(posedge _if.clk) begin _if.sa4 <= 4'h0; _if.ua4 <= 4'h0; _if.a4 <= 4'h1; _if.sb8 <= 8'h7F; _if.a8 <= 8'hFF; _if.b8 <= 8'h01; _if.ub8 <= 8'h00; _if.c9 <= 9'h100; _if.x2 <= 2'd0; end
        @(posedge _if.clk) begin _if.sa4 <= 4'h8; _if.ua4 <= 4'h3; _if.a4 <= 4'h5; _if.sb8 <= 8'h00; _if.a8 <= 8'h00; _if.b8 <= 8'h00; _if.ub8 <= 8'h08; _if.c9 <= 9'h000; _if.x2 <= 2'd1; end
        @(posedge _if.clk) begin _if.sa4 <= 4'h1; _if.ua4 <= 4'h1; _if.a4 <= 4'h1; _if.sb8 <= 8'h01; _if.a8 <= 8'h01; _if.b8 <= 8'h00; _if.ub8 <= 8'h01; _if.c9 <= 9'h001; _if.x2 <= 2'd1; end
        @(posedge _if.clk) begin _if.sa4 <= 4'h7; _if.ua4 <= 4'hF; _if.a4 <= 4'h9; _if.sb8 <= 8'hF0; _if.a8 <= 8'hFE; _if.b8 <= 8'h01; _if.ub8 <= 8'hFE; _if.c9 <= 9'h0FE; _if.x2 <= 2'd2; end
        @(posedge _if.clk) begin _if.sa4 <= 4'hC; _if.ua4 <= 4'h8; _if.a4 <= 4'h2; _if.sb8 <= 8'hFC; _if.a8 <= 8'h00; _if.b8 <= 8'h00; _if.ub8 <= 8'hFF; _if.c9 <= 9'h0FF; _if.x2 <= 2'd3; end
        @(posedge _if.clk) begin _if.sa4 <= 4'hE; _if.ua4 <= 4'hF; _if.a4 <= 4'h3; _if.sb8 <= 8'hFE; _if.a8 <= 8'hFF; _if.b8 <= 8'hFF; _if.ub8 <= 8'hFF; _if.c9 <= 9'h1FE; _if.x2 <= 2'd2; end
        @(posedge _if.clk) begin _if.sa4 <= 4'h0; _if.ua4 <= 4'h0; _if.a4 <= 4'h8; _if.sb8 <= 8'h00; _if.a8 <= 8'h7F; _if.b8 <= 8'h81; _if.ub8 <= 8'h00; _if.c9 <= 9'h100; _if.x2 <= 2'd0; end
        @(posedge _if.clk) begin _if.sa4 <= 4'hF; _if.ua4 <= 4'h0; _if.a4 <= 4'h0; _if.sb8 <= 8'hFF; _if.a8 <= 8'h0F; _if.b8 <= 8'hF0; _if.ub8 <= 8'h0F; _if.c9 <= 9'h0FF; _if.x2 <= 2'd1; end

        // 9-bit sum corners (0x1FE, 0xFF, 0) and ua4 = 0 for the 32-bit unique cases
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'hFF; _if.ua4 <= 4'h0; _if.x2 <= 2'd0; end
        @(posedge _if.clk) begin _if.a8 <= 8'hFF; _if.b8 <= 8'h00; _if.ua4 <= 4'h1; _if.x2 <= 2'd3; end
        @(posedge _if.clk) begin _if.a8 <= 8'h80; _if.b8 <= 8'h7F; _if.ua4 <= 4'h0; _if.x2 <= 2'd2; end
        @(posedge _if.clk) begin _if.a8 <= 8'h00; _if.b8 <= 8'h00; _if.ua4 <= 4'h2; _if.x2 <= 2'd1; end

        // sparse 16-bit case items (0, 1000, 40000), as the selector and as a sum
        @(posedge _if.clk) begin _if.a16 <= 16'd0;     _if.b16 <= 16'd0; _if.x2 <= 2'd0; end
        @(posedge _if.clk) begin _if.a16 <= 16'd1000;  _if.b16 <= 16'd0; _if.x2 <= 2'd1; end
        @(posedge _if.clk) begin _if.a16 <= 16'd40000; _if.b16 <= 16'd0; _if.x2 <= 2'd2; end
        @(posedge _if.clk) begin _if.a16 <= 16'd39000; _if.b16 <= 16'd1000; _if.x2 <= 2'd3; end
        @(posedge _if.clk) begin _if.a16 <= 16'hFFFF;  _if.b16 <= 16'h0001; _if.x2 <= 2'd0; end
        @(posedge _if.clk) begin _if.a16 <= 16'd999;   _if.b16 <= 16'd1;   _if.x2 <= 2'd1; end

        repeat (600) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.sa4 <= lfsr[3:0];
                _if.ua4 <= lfsr[7:4];
                _if.a4  <= lfsr[11:8];
                _if.sb8 <= lfsr[19:12];
                _if.a8  <= lfsr[27:20];
                _if.b8  <= {lfsr[3:0], lfsr[31:28]};
                _if.ub8 <= {lfsr[7:4], lfsr[3:0]} ^ lfsr[15:8];
                _if.c9  <= lfsr[24:16];
                _if.x2  <= lfsr[13:12];
                _if.a16 <= lfsr[15:0] ^ {lfsr[7:0], lfsr[31:24]};
                _if.b16 <= (lfsr[16] ? lfsr[31:16] : 16'd40000 - lfsr[15:0]);
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
