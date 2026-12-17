module uut_tb(
    uut_if.master _if
);
    initial begin
        _if.clk = 1'b0;
        _if.rst_n = 1'b1;
        _if.a = 1'b0;
        #1  _if.rst_n = 1'b0;
        #11 _if.rst_n = 1'b1;
    end

    always #5 _if.clk = ~_if.clk;

    always @(posedge _if.clk) begin
        if (_if.rst_n) _if.a <= ~_if.a;
    end

    initial begin
        repeat (8) @(posedge _if.clk);
        $finish();
    end
endmodule
