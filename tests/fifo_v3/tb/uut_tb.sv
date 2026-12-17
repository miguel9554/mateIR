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
        _if.push_i = 1'b0;
        _if.pop_i = 1'b0;
        _if.data_i = '0;
    end

    // Synchronous driver. push_i/pop_i driven now are sampled by the DUT one edge
    // later, so the decision uses the occupancy predicted after the current edge
    // (usage_o is the pre-edge count, 0..DEPTH=5; push_i/pop_i/flush_i read here are
    // the values the DUT samples at this very edge).
    always @(posedge _if.clk_i) begin
        static int cycle = 0;
        int cnt, cnt_n;
        logic flush_n;

        if (_if.rst_ni) begin
            cnt = int'(_if.usage_o);
            if (_if.flush_i) cnt_n = 0;
            else begin
                cnt_n = cnt;
                if (_if.push_i && cnt < 5) cnt_n++;
                if (_if.pop_i && cnt > 0) cnt_n--;
            end

            if (cycle < 300) begin
                flush_n = ($urandom_range(31) == 0);
                _if.flush_i <= flush_n;
                _if.push_i <= !flush_n && (cnt_n < 5) && ($urandom_range(1) == 1);
                _if.pop_i <= !flush_n && (cnt_n > 0) && ($urandom_range(1) == 1);
                _if.data_i <= 16'($urandom());
            end
            if (cycle == 300) $finish;
            cycle++;
        end
    end
endmodule
