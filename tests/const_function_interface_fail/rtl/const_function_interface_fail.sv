interface function_if;
    function automatic int f();
        return 1;
    endfunction
    localparam int K = f();
endinterface

module const_function_interface_fail;
    function_if instance_if();
endmodule
