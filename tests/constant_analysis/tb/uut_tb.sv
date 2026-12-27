module uut_tb( uut_if.master _if );
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    always @(posedge _if.clk)
        if (!_if.rst_n) _if.data <= '0;
        else _if.data <= _if.data + 8'd17;

    initial begin
        repeat (40) @(posedge _if.clk);
        $finish;
    end
endmodule
