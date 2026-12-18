module const_function_module_fail;
    function automatic int f();
        return 1;
    endfunction
    localparam int K = f();
endmodule
