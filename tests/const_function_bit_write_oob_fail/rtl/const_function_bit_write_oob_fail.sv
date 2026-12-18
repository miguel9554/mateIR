package const_function_bit_write_oob_fail_pkg;
    function automatic int f();
        logic [7:0] a;
        a[8] = 1'b1;
        return 0;
    endfunction
    localparam int K = f();
endpackage

module const_function_bit_write_oob_fail;
endmodule
