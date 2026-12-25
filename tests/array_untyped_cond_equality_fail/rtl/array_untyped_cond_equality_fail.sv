module array_untyped_cond_equality_fail(input logic [7:0] a);
    logic [7:0] x [0:1];
    logic y;
    assign x = '{a, a};
    assign y = x == (a[0] ? x : '{a, a});
endmodule
