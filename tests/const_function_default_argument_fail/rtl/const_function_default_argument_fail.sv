package const_function_default_argument_fail_pkg;
    function automatic int f(input int n = 1);
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_default_argument_fail;
endmodule
