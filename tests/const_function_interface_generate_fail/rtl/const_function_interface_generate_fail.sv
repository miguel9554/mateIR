interface generate_call_if;
    function automatic int f();
        return 1;
    endfunction
    if (1) begin : g
        localparam int K = f();
    end
endinterface

module const_function_interface_generate_fail;
    generate_call_if a();
endmodule
