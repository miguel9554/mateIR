package const_function_constant_context_fail_pkg;
    function automatic int f(input int n);
        logic [f(0):0] x;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_constant_context_fail;
endmodule
