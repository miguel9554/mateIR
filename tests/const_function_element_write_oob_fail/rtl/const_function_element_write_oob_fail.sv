package const_function_element_write_oob_fail_pkg;
    function automatic int f();
        int a[2:5];
        a[1] = 3;
        return 0;
    endfunction
    localparam int K = f();
endpackage

module const_function_element_write_oob_fail;
endmodule
