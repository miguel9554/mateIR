module cast_member_unknown_fail;
    typedef struct packed { int a; } inner_t;
    typedef struct packed { inner_t b; } cfg_t;
    localparam cfg_t P = '{b: '{a: 4}};
    localparam int BAD = P.b.missing'(1);
endmodule
