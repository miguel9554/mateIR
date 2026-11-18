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

    // Stimulus only: inputs from an LFSR, every index and window kept in range.
    always @(posedge _if.clk) begin
        logic [63:0] lfsr;
        logic [63:0] r;

        lfsr = 64'h5A3C_96E1_0F2D_B487;
        _if.in <= '0;
        _if.bi <= '0;
        _if.ei <= '0;
        _if.up <= '0;
        _if.dn <= 5'd7;
        _if.ai <= '0;
        _if.si <= '0;
        _if.ui <= 3'd2;
        _if.us <= '0;

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        repeat (1000) begin
            lfsr = {lfsr[62:0], lfsr[63] ^ lfsr[62] ^ lfsr[60] ^ lfsr[59]};
            r = lfsr;
            @(posedge _if.clk) begin
                _if.in <= {r[15:0], r[63:32]};
                _if.bi <= r[2:0];
                _if.ei <= r[4:3];
                _if.up <= r[9:5] % 5'd25;
                _if.dn <= 5'd7 + r[14:10] % 5'd25;
                _if.ai <= r[19:16] % 4'd13;
                _if.si <= {r[22], r[22:20]};
                _if.ui <= 3'd2 + r[29:27] % 3'd6;
                _if.us <= 3'(r[32:30] % 3'd6) - 3'd3;
            end
        end

        repeat (4) @(posedge _if.clk);
        $finish;
    end

endmodule
