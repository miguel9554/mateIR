package const_function_step_limit_fail_pkg;
    function automatic int f(input int n);
        while (n) ;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_step_limit_fail;
endmodule
