package const_function_member_write_nonstruct_fail_pkg;
    function automatic int f();
        int a;
        a.m = 3;
        return 0;
    endfunction
    localparam int K = f();
endpackage

module const_function_member_write_nonstruct_fail;
endmodule
