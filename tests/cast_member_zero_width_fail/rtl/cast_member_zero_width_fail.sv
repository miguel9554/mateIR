module cast_member_zero_width_fail;
    typedef struct packed { int w; } cfg_t;
    localparam cfg_t P = '{w: 0};
    localparam int BAD = P.w'(1);
endmodule
