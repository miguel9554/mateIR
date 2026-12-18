module struct_array_const_oob_read_fail (input logic d, output logic q);
    typedef struct { logic m [2]; } payload_t;
    localparam payload_t P = '{m: '{1'b0, 1'b1}};
    localparam logic X = P.m[2];
    assign q = d ^ X;
endmodule
