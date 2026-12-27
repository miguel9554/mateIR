module constant_mixed_signal_division_fail(input logic clk, input int data, output int q);
    function automatic int mixed(input int n, input int x);
        return n / 3 + x;
    endfunction
    always_ff @(posedge clk) q <= mixed(data, 6);
endmodule
