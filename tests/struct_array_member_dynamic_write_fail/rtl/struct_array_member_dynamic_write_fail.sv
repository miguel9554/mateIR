module struct_array_member_dynamic_write_fail (input logic d, i);
    typedef struct { logic m [2]; } payload_t;
    payload_t s;
    assign s.m[i] = d;
endmodule
