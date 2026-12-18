package const_function_foreach_fail_pkg;
    function automatic int f(input int n);
        int a[2];
        foreach (a[i]) n += i;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_foreach_fail;
endmodule
