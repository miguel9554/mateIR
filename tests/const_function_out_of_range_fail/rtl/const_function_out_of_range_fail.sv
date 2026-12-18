package const_function_out_of_range_fail_pkg;
    function automatic int f(input int n);
        int a[0:1] = '{1, 2};
        return a[n];
    endfunction
    localparam int K = f(2);
endpackage

module const_function_out_of_range_fail;
endmodule
