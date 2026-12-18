module uut_tb(
    uut_if.master _if
);
    initial begin
        _if.clk = 1'b0;
        forever #5 _if.clk = ~_if.clk;
    end
    initial begin
        _if.rst_n = 1'b1;
        #1 _if.rst_n = 1'b0;
        #20 _if.rst_n = 1'b1;
    end
    initial begin
        repeat (40) @(posedge _if.clk);
        $finish;
    end
    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            _if.d.lane[0] <= 8'h13;
            _if.d.lane[1] <= 8'h5B;
        end else begin
            _if.d.lane[0] <= _if.d.lane[0] + 8'h27;
            _if.d.lane[1] <= _if.d.lane[1] + 8'h41;
        end
    end
endmodule
