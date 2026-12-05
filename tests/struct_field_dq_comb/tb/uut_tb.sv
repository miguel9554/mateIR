module uut_tb(
    uut_if.master _if
);
    logic [7:0] cycle;

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #20ns _if.rst_n = 1'b1;
    end

    initial begin
        cycle = 8'h00;
        repeat (64) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            _if.sel <= 2'b00;
            _if.en <= 1'b0;
            _if.a <= 8'h00;
            _if.b <= 4'h0;
            cycle <= 8'h00;
        end else begin
            _if.sel <= cycle[1:0];
            _if.en <= cycle[2];
            _if.a <= cycle * 8'd37 + 8'd5;
            _if.b <= cycle[3:0] + cycle[7:4];
            cycle <= cycle + 8'h01;
        end
    end
endmodule
