package const_function_real_fail_pkg;
    function automatic int f(input int n);
        real r;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_real_fail;
endmodule
