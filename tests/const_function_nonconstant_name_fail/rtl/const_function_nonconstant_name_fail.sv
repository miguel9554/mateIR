package const_function_nonconstant_name_fail_pkg;
    task t;
    endtask
    function automatic int f(input int n);
        return n + t;
    endfunction
    localparam int K = f(1);
endpackage

module const_function_nonconstant_name_fail;
endmodule
