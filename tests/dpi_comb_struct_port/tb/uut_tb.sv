module uut_tb(
    uut_if.master _if
);
    initial begin
        _if.clk = 1'b0;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1 _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    always #5 _if.clk = ~_if.clk;

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            _if.din_a <= 8'h00;
            _if.din_b <= 8'h00;
            _if.din_c <= 8'h00;
        end else begin
            _if.din_a <= _if.din_a + 8'h1d;
            _if.din_b <= _if.din_b + 8'h2b;
            _if.din_c <= _if.din_c + 8'h05;
        end
    end

    initial begin
        repeat (60) @(posedge _if.clk);
        $finish();
    end
endmodule
