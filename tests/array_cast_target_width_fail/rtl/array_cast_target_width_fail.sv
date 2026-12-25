module array_cast_target_width_fail(input logic [17:0] x);
    typedef logic [8:0] source_t [0:1];
    logic [7:0] q [0:1];
    assign q = (source_t'(x));
endmodule
