package const_function_late_param_fail_pkg;
    function automatic int f(input int n);
        return Late;
    endfunction
    localparam int K = f(1);
    localparam int Late = 2;
endpackage

module const_function_late_param_fail;
endmodule
