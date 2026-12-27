module const_function_duplicate_named_fail;
    function automatic int f(input int a, input int b);
        return a + b;
    endfunction
    localparam int K = f(.a(1), .a(2), .b(3));
endmodule
