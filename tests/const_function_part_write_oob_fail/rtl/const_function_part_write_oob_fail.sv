package const_function_part_write_oob_fail_pkg;
    function automatic int f();
        logic [7:0] a;
        a[1 -: 3] = 3'b101;
        return 0;
    endfunction
    localparam int K = f();
endpackage

module const_function_part_write_oob_fail;
endmodule
