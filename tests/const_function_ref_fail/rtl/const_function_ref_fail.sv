package const_function_ref_fail_pkg;
    function automatic int f(ref int n);
        n = 1;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_ref_fail;
endmodule
