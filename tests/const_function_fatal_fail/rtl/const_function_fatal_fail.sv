package const_function_fatal_fail_pkg;
    function automatic int f(input int n);
        if (n) $fatal(1, "bad input %0d", n);
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_fatal_fail;
endmodule
