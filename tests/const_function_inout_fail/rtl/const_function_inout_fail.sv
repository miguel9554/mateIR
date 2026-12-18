package const_function_inout_fail_pkg;
    function automatic int f(inout int n);
        n = 1;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_inout_fail;
endmodule
