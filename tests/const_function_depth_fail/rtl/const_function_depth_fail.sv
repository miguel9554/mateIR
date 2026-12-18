package const_function_depth_fail_pkg;
    function automatic int f(input int n);
        return f(n + 1);
    endfunction
    localparam int K = f(1);
endpackage

module const_function_depth_fail;
endmodule
