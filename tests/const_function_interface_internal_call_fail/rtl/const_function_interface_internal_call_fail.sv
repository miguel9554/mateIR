interface internal_call_if;
    function automatic logic f();
        return 1'b1;
    endfunction
    logic value;
    assign value = f();
endinterface

module const_function_interface_internal_call_fail;
    internal_call_if a();
endmodule
