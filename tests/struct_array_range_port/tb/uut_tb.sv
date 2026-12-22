module uut_tb(uut_if.master _if);
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    always @(posedge _if.clk)
        _if.in <= _if.in + 32'h1D2E3F41;

    initial begin
        repeat (24) @(negedge _if.clk);
        $finish;
    end
endmodule
