module uut_tb(
    uut_if.master _if
);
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
        repeat (10) @(posedge _if.clk);
        if (_if.shadow_o !== 56'h04_04_04_04_0c_30_04)
            $fatal(1, "shadowing results: %h", _if.shadow_o);
        $finish;
    end
endmodule
