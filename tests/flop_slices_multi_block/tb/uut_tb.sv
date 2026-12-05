module uut_tb(
    uut_if.master _if
);
    function automatic logic [31:0] next_lfsr(input logic [31:0] value);
        next_lfsr = {value[30:0], value[31] ^ value[21] ^ value[1] ^ value[0]};
    endfunction

    logic [31:0] lfsr;
    logic [7:0]  cycle;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
        // Re-assert reset mid-run to check per-slice reset values again.
        #200ns _if.rst_n = 1'b0;
        #17ns _if.rst_n = 1'b1;
    end

    initial begin
        repeat (120) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'hACE1_2468;
            cycle <= 8'h00;
            _if.en <= 4'h0;
            _if.d <= 32'h0;
        end else begin
            lfsr <= next_lfsr(next_lfsr(next_lfsr(lfsr ^ {24'h0, cycle})));
            cycle <= cycle + 8'h01;
            _if.en <= lfsr[3:0];
            _if.d <= lfsr ^ {lfsr[15:0], lfsr[31:16]};
        end
    end
endmodule
