package const_function_select_write_fail_pkg;
    function automatic int f(input int n);
        logic [3:0] bits;
        bits[n] = 1'b1;
        return bits;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_select_write_fail;
endmodule
