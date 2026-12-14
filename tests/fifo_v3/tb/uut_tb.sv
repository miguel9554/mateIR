module uut_tb(uut_if.master _if);
    initial _if.clk_i = 1'b0;
    always #5 _if.clk_i = ~_if.clk_i;

    initial begin
        _if.rst_ni = 1'b0;
        _if.flush_i = 1'b0;
        _if.push_i = 1'b0;
        _if.pop_i = 1'b0;
        _if.data_i = '0;

        repeat (3) @(negedge _if.clk_i);
        _if.rst_ni = 1'b1;

        repeat (300) begin
            @(negedge _if.clk_i);
            _if.flush_i = ($urandom_range(31) == 0);
            _if.push_i = !_if.flush_i && !_if.full_o && ($urandom_range(1) == 1);
            _if.pop_i = !_if.flush_i && !_if.empty_o && ($urandom_range(1) == 1);
            _if.data_i = 16'($urandom());
        end

        @(negedge _if.clk_i);
        $finish;
    end
endmodule
