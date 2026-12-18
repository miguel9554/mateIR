package const_function_static_init_fail_pkg;
    function automatic int f(input int n);
        static int s = 1;
        return s;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_static_init_fail;
endmodule
