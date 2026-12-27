module constant_unused_undeclared_fail;
    localparam int K = 0 && undecl;
endmodule
