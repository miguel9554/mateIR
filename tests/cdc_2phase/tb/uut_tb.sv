module uut_tb(uut_if.master _if);
    initial begin
        _if.src_clk_i = 1'b0;
        _if.dst_clk_i = 1'b0;
    end

    // Source posedges occur at odd times and destination posedges at even times.
    always #5 _if.src_clk_i = ~_if.src_clk_i;
    always #6 _if.dst_clk_i = ~_if.dst_clk_i;

    // Async resets: asserted together at 1 ns, each released at its third clock negedge
    // (src 30 ns, dst 36 ns).
    initial begin
        _if.src_rst_ni = 1'b1;
        #1  _if.src_rst_ni = 1'b0;
        #29 _if.src_rst_ni = 1'b1;
    end

    initial begin
        _if.dst_rst_ni = 1'b1;
        #1  _if.dst_rst_ni = 1'b0;
        #35 _if.dst_rst_ni = 1'b1;
    end

    initial begin
        _if.src_valid_i = 1'b0;
        _if.src_data_i = '0;
        _if.dst_ready_i = 1'b0;
    end

    // Source domain: a new item is presented only when the previous one was accepted
    // (or none was pending); valid and data are held while src_ready_o is low.
    always @(posedge _if.src_clk_i) begin
        static int cycle = 0;

        if (_if.src_rst_ni && _if.dst_rst_ni) begin
            if (!(_if.src_valid_i && !_if.src_ready_o)) begin
                _if.src_valid_i <= (cycle < 300) && ($urandom_range(1) == 1);
                _if.src_data_i <= 16'($urandom());
            end
            if (cycle == 340) $finish;
            cycle++;
        end
    end

    // Destination domain.
    always @(posedge _if.dst_clk_i) begin
        if (_if.dst_rst_ni) _if.dst_ready_i <= ($urandom_range(1) == 1);
    end
endmodule
