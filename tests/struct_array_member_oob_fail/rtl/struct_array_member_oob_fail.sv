module struct_array_member_oob_fail (input logic d);
    typedef struct { logic m [2]; } payload_t;
    payload_t s;
    assign s.m[2] = d;
endmodule
