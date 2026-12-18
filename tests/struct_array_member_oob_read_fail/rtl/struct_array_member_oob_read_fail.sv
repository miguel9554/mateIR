module struct_array_member_oob_read_fail (input logic d, output logic q);
    typedef struct { logic m [2]; } payload_t;
    payload_t s;
    assign s.m[0] = d;
    assign s.m[1] = ~d;
    assign q = s.m[2];
endmodule
