package const_function_part_write_wide_fail_pkg;
    function automatic int f();
        logic [7:0] a;
        a[8:0] = 9'b0;
        return 0;
    endfunction
    localparam int K = f();
endpackage

module const_function_part_write_wide_fail;
endmodule
