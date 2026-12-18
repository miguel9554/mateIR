module struct_array_member_shape_fail (input logic d);
    typedef struct { logic m [3]; } payload_t;
    payload_t s;
    logic a [2];
    assign a[0] = d;
    assign a[1] = ~d;
    assign s.m = a;
endmodule
