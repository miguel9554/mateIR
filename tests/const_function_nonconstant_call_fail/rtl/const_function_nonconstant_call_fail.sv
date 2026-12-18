package const_function_nonconstant_call_fail_pkg;
    function automatic int f(input int n);
        return $random();
    endfunction
    localparam int K = f(1);
endpackage

module const_function_nonconstant_call_fail;
endmodule
