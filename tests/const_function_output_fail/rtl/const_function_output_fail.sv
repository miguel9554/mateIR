package const_function_output_fail_pkg;
    function automatic int f(output int n);
        n = 1;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_output_fail;
endmodule
