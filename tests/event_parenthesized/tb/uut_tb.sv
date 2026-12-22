module uut_tb(uut_if.master _if);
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
        _if.rst = 1'b0;
        #1ns _if.rst = 1'b1;
        #12ns _if.rst = 1'b0;
    end

    always @(posedge _if.clk) _if.d <= ~_if.d;

    initial begin
        repeat (20) @(negedge _if.clk);
        $finish;
    end
endmodule
