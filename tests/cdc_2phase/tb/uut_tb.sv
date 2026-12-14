module uut_tb(uut_if.master _if);
    initial begin
        _if.src_clk_i = 1'b0;
        _if.dst_clk_i = 1'b0;
    end

    // Source posedges occur at odd times and destination posedges at even times.
    always #5 _if.src_clk_i = ~_if.src_clk_i;
    always #6 _if.dst_clk_i = ~_if.dst_clk_i;

    initial begin
        _if.src_rst_ni = 1'b0;
        _if.dst_rst_ni = 1'b0;

        fork
            begin
                repeat (3) @(negedge _if.src_clk_i);
                _if.src_rst_ni = 1'b1;
            end
            begin
                repeat (3) @(negedge _if.dst_clk_i);
                _if.dst_rst_ni = 1'b1;
            end
        join
    end

    initial begin
        bit stalled;
        _if.src_valid_i = 1'b0;
        _if.src_data_i = '0;

        wait (_if.src_rst_ni && _if.dst_rst_ni);
        for (int cycle = 0; cycle < 340; cycle++) begin
            @(posedge _if.src_clk_i);
            stalled = _if.src_valid_i && !_if.src_ready_o;
            @(negedge _if.src_clk_i);
            if (!stalled) begin
                _if.src_valid_i = (cycle < 300) && ($urandom_range(1) == 1);
                _if.src_data_i = 16'($urandom());
            end
        end
        $finish;
    end

    initial begin
        _if.dst_ready_i = 1'b0;
        wait (_if.dst_rst_ni);
        forever begin
            @(negedge _if.dst_clk_i);
            _if.dst_ready_i = ($urandom_range(1) == 1);
        end
    end
endmodule
