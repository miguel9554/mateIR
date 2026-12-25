module array_cast_size_const_fail(input logic [7:0] a);
    typedef logic [7:0] row_t [0:1];
    localparam row_t P = row_t'(8'h12);
endmodule
