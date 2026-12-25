module array_cast_target_item_fail(input logic [17:0] x);
    typedef logic signed [7:0] source_t [0:1];
    logic [7:0] q [0:0][0:1];
    assign q = '{source_t'(x[15:0])};
endmodule
