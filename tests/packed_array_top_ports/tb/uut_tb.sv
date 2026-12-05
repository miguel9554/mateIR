// Drives stimulus only; Verilator vs DPI model comparison does the checking.
module uut_tb(
    uut_if.master _if
);
    function automatic logic [31:0] next_lfsr(input logic [31:0] value);
        next_lfsr = {value[30:0], value[31] ^ value[21] ^ value[1] ^ value[0]};
    endfunction

    initial _if.clk = 1'b0;
    always #5 _if.clk = ~_if.clk;

    initial begin
        _if.rst_n = 1'b1;
        #1  _if.rst_n = 1'b0;
        #12 _if.rst_n = 1'b1;
    end

    initial begin
        repeat (200) @(posedge _if.clk);
        $finish;
    end

    logic [31:0] lfsr;
    initial lfsr = 32'h1ACE_B00C;
    always @(posedge _if.clk) begin
        lfsr = next_lfsr(lfsr);
        _if.nib_i <= lfsr[7:0];
        _if.st_i  <= lfsr[15:8];
        _if.rs_i  <= lfsr[21:16];
        _if.r1_i  <= lfsr[24:22];
    end
endmodule
