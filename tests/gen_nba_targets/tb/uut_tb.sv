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
            _if.sel_i <= 2'h0;
            _if.a_i <= 8'h00;
            _if.b_i <= 8'h00;
        end else begin
            _if.sel_i <= _if.sel_i + 2'h1;
            _if.a_i <= _if.a_i + 8'h1d;
            _if.b_i <= _if.b_i + 8'h2b;
        end
    end

    initial begin
        repeat (200) @(posedge _if.clk);
        $finish();
    end
endmodule
