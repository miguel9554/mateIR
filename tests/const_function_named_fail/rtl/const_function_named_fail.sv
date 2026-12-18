package const_function_named_fail_pkg;
    function automatic int f(input int n);
        return n;
    endfunction
    localparam int K = f(.n(1));
endpackage

module const_function_named_fail;
endmodule
