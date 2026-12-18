module struct_array_member_partial_fail (input logic d);
    typedef struct { logic m [2]; } payload_t;
    payload_t s;
    assign s.m[0] = d;
endmodule
