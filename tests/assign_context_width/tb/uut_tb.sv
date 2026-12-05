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
        _if.ua8 <= '0;
        _if.ub8 <= '0;
        _if.sa8 <= '0;
        _if.sb8 <= '0;
        _if.c   <= 1'b0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        // corner values: carry, sign bit set and clear, both conditional arms
        @(posedge _if.clk) begin _if.ua8 <= 8'h00; _if.ub8 <= 8'h00; _if.sa8 <= 8'h00; _if.sb8 <= 8'h00; _if.c <= 1'b0; end
        @(posedge _if.clk) begin _if.ua8 <= 8'hFF; _if.ub8 <= 8'h01; _if.sa8 <= 8'h80; _if.sb8 <= 8'h80; _if.c <= 1'b1; end
        @(posedge _if.clk) begin _if.ua8 <= 8'h80; _if.ub8 <= 8'h80; _if.sa8 <= 8'h7F; _if.sb8 <= 8'hFF; _if.c <= 1'b0; end
        @(posedge _if.clk) begin _if.ua8 <= 8'hFF; _if.ub8 <= 8'hFF; _if.sa8 <= 8'hFF; _if.sb8 <= 8'h7F; _if.c <= 1'b1; end

        repeat (300) begin
            lfsr = {lfsr[30:0], lfsr[31] ^ lfsr[21] ^ lfsr[1] ^ lfsr[0]};
            @(posedge _if.clk) begin
                _if.ua8 <= lfsr[7:0];
                _if.ub8 <= lfsr[15:8];
                _if.sa8 <= lfsr[23:16];
                _if.sb8 <= lfsr[31:24];
                _if.c   <= lfsr[5];
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
