package const_function_string_fail_pkg;
    function automatic int f(input int n);
        string s;
        return n;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_string_fail;
endmodule
