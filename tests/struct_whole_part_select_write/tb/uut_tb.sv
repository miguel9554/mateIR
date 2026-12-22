module uut_tb(uut_if.master _if);
    logic [31:0] lfsr;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    initial begin
        repeat (200) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            lfsr <= 32'h1BAD_C0DE;
            _if.in <= '0;
            _if.x <= '0;
        end else begin
            lfsr <= tb_pkg::next_lfsr(lfsr);
            _if.in <= lfsr;
            _if.x <= lfsr ^ 32'h0F0F_F0F0;
        end
    end
endmodule
