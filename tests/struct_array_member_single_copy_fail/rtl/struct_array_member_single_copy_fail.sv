module struct_array_member_single_copy_fail (input logic d);
    typedef struct { logic m [1]; } payload_t;
    payload_t s;
    logic a [1];
    assign a = d;
    assign s.m = a;
endmodule
