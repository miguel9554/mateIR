module uut_tb(uut_if.master _if);
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    always @(posedge _if.clk)
        _if.din <= _if.din + 6'h17;

    initial begin
        repeat (24) @(negedge _if.clk);
        $finish;
    end
endmodule
