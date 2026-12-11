module uut_tb(
    uut_if.master _if
);
    // Distinct periods so posedges rarely coincide.
    initial _if.clk_a = 1'b0;
    always #5 _if.clk_a = ~_if.clk_a;

    initial _if.clk_b = 1'b0;
    always #6 _if.clk_b = ~_if.clk_b;

    // Async resets: unasserted -> asserted -> released.
    initial begin
        _if.rst_a_n = 1'b1;
        #1 _if.rst_a_n = 1'b0;
        #12 _if.rst_a_n = 1'b1;
    end

    initial begin
        _if.rst_b_n = 1'b1;
        #1 _if.rst_b_n = 1'b0;
        #17 _if.rst_b_n = 1'b1;
    end

    logic [7:0] lfsr = 8'hA5;
    initial begin
        _if.data_in  = '0;
        _if.valid_in = 1'b0;
        _if.req_in   = 1'b0;
        _if.en_in    = 1'b0;
    end
    always @(posedge _if.clk_a) begin
        lfsr         <= {lfsr[6:0], lfsr[7] ^ lfsr[5] ^ lfsr[4] ^ lfsr[3]};
        _if.data_in  <= lfsr[3:0];
        _if.valid_in <= lfsr[4];
        _if.req_in   <= lfsr[5];
        _if.en_in    <= lfsr[6] | lfsr[7];
    end

    initial begin
        repeat (200) @(posedge _if.clk_a);
        $finish();
    end
endmodule
