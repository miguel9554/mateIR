module array_cond_target_port_fail(input logic [7:0] a);
    logic [7:0] x [0:1];
    assign x = '{a, a};
    child u(.x(a[0] ? x : x));
endmodule

module child(input logic [8:0] x [0:1]);
endmodule
