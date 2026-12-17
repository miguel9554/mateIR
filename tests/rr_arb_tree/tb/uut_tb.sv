module uut_tb(uut_if.master _if);
    initial _if.clk_i = 1'b0;
    always #5 _if.clk_i = ~_if.clk_i;

    // Async reset: asserted at 1 ns, released at the third negedge (30 ns).
    initial begin
        _if.rst_ni = 1'b1;
        #1  _if.rst_ni = 1'b0;
        #29 _if.rst_ni = 1'b1;
    end

    initial begin
        _if.flush_i = 1'b0;
        _if.req_i = '0;
        _if.data_i = '0;
        _if.gnt_i = 1'b0;
    end

    always @(posedge _if.clk_i) begin
        static int cycle = 0;

        if (_if.rst_ni) begin
            if (cycle < 300) begin
                _if.flush_i <= ($urandom_range(31) == 0);
                _if.req_i <= 4'($urandom());
                _if.data_i <= {$urandom(), $urandom()};
                _if.gnt_i <= ($urandom_range(1) == 1);
            end
            if (cycle == 300) $finish;
            cycle++;
        end
    end
endmodule
