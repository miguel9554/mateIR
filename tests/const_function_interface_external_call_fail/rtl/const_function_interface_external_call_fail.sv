interface external_call_if;
    function automatic logic f();
        return 1'b1;
    endfunction
endinterface

module const_function_interface_external_call_fail(output logic value_o);
    external_call_if a();
    assign value_o = a.f();
endmodule
