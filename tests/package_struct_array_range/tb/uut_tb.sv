module uut_tb(uut_if.master _if);
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        repeat (6) @(negedge _if.clk);
        $finish;
    end
endmodule
