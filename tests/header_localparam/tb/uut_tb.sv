module uut_tb (
    uut_if.master _if
);
    tb_pkg::lfsr#(64) rng = new(64'hC0FF_EE12_3456_789A);

    initial begin
        _if.clk = 1'b0;
        forever #5ns _if.clk = ~_if.clk;
    end

    initial begin
        _if.rst_n = 1'b1;
        #1ns _if.rst_n = 1'b0;
        #12ns _if.rst_n = 1'b1;
    end

    initial begin
        repeat (400) @(posedge _if.clk);
        $finish;
    end

    always @(posedge _if.clk) begin
        logic [63:0] draw;
        draw = rng.get_next();
        _if.addr <= draw[4:0];
        _if.din  <= draw[15:8];
    end
endmodule
