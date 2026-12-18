module const_function_module_late_fail;
    localparam int K = f();
    localparam int Later = 7;
    function automatic int f();
        return Later;
    endfunction
endmodule
