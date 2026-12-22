module cast_member_formal_fail;
    typedef struct packed { int a; } inner_t;
    typedef struct packed { inner_t b; } cfg_t;
    localparam cfg_t P = '{b: '{a: 4}};

    function automatic int h(input cfg_t c);
        return c.b.a'(255);
    endfunction
    localparam int BAD = h(P);
endmodule
