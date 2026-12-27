module uut_tb(uut_if.master _if);
    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #26ns _if.rst_n = 1'b1;
    end

    logic [4:0] stimulus = '0;
    always @(posedge _if.clk) begin
        if (!_if.rst_n) begin
            stimulus <= '0;
            {_if.b, _if.s} <= '0;
        end else begin
            stimulus <= stimulus + 5'd1;
            {_if.b, _if.s} <= stimulus;
        end
    end

    initial begin
        wait (_if.rst_n == 1'b0);
        wait (_if.rst_n == 1'b1);
        repeat (35) @(negedge _if.clk);
        $finish;
    end
endmodule
