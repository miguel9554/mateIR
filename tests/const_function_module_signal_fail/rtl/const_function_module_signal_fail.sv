module const_function_module_signal_fail;
    wire signal_value;
    function automatic int f();
        return signal_value;
    endfunction
    localparam int K = f();
endmodule
