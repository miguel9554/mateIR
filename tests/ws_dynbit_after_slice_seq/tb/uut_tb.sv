module uut_tb(
    uut_if.master _if
);
    function automatic logic [31:0] next_lfsr(input logic [31:0] value);
        next_lfsr = {value[30:0], value[31] ^ value[21] ^ value[1] ^ value[0]};
    endfunction

    initial begin
        _if.clk = 1'b0;
        forever #5 _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1  _if.rst_n = 1'b0;
        #20 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (300) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin : drive_sync
        logic [31:0] lfsr;
        logic [8:0]  cycle;

        lfsr = 32'hDEAD_BEEF;

        @(posedge _if.clk) begin
            _if.a <= '0;
            _if.k <= '0;
            _if.s <= '0;
            _if.b <= '0;
        end

        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);

        for (cycle = 0; cycle < 250; cycle = cycle + 1) begin
            lfsr = next_lfsr(next_lfsr(lfsr ^ {cycle, 8'hA5, cycle[6:0], 8'h3C}));
            @(posedge _if.clk) begin
                _if.a <= lfsr[3:0];
                _if.k <= lfsr[6:4];
                _if.s <= lfsr[7:7];
                _if.b <= lfsr[8:8];
            end
        end
    end

endmodule
