module array_vector_concat_fail(input logic [7:0] a);
    logic [7:0] x [0:1];
    logic [23:0] y;
    assign x = '{a, a};
    assign y = {a, x};
endmodule
