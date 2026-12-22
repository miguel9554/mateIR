module cast_member_nonintegral_fail;
    typedef struct { int a; } inner_t;
    typedef struct { inner_t b; } cfg_t;
    localparam cfg_t P = '{b: '{a: 4}};
    localparam int BAD = P.b'(1);
endmodule
