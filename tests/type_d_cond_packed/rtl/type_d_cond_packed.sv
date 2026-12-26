package type_d_cond_packed_pkg;
    typedef struct packed {logic [5:0] h, l;} w_t;
    typedef struct packed {logic a; logic [1:0] b;} n_t;
    typedef struct packed {logic [3:0] a, b;} t_t;
    typedef t_t [1:0] pa_t;
    typedef union packed {logic [7:0] v; t_t p;} un_t;
    typedef logic [11:0] vec_t;
endpackage

// A packed `?:` is one value: signed only if both arms are, at one width with the context
// (IEEE 1800-2023 11.4.11, 11.8.1), and converted to the target afterwards.
module type_d_cond_packed_w import type_d_cond_packed_pkg::*; (input w_t i, output logic [11:0] o);
    assign o = i;
endmodule

module type_d_cond_packed_n import type_d_cond_packed_pkg::*; (input n_t i, output logic [2:0] o);
    assign o = i;
endmodule

module type_d_cond_packed_t import type_d_cond_packed_pkg::*; (input t_t i, output logic [7:0] o);
    assign o = i;
endmodule

module type_d_cond_packed_a import type_d_cond_packed_pkg::*; (input pa_t i, output logic [15:0] o);
    assign o = i;
endmodule

module type_d_cond_packed_u import type_d_cond_packed_pkg::*; (input un_t i, output logic [7:0] o);
    assign o = i;
endmodule

module type_d_cond_packed_v import type_d_cond_packed_pkg::*; (input vec_t i, output logic [11:0] o);
    assign o = i;
endmodule

module type_d_cond_packed
    import type_d_cond_packed_pkg::*;
    (input logic clk, rst_n, input logic [23:0] x,
     output logic [2843:0] y, z);
    /* verilator lint_off WIDTH */
    localparam logic signed [3:0] KS = -4'sd4, KS4 = -4'sd7;
    localparam logic signed [2:0] KS3 = -3'sd2;
    localparam logic [2:0] KU = 3'd5;
    localparam t_t KST = 8'ha6;

    logic c, c2;
    logic signed [3:0] s, s4;
    logic signed [2:0] s3;
    logic [2:0] u;
    t_t st;
    assign c = x[0];
    assign c2 = x[1];
    assign s = x[7:4];
    assign s4 = x[11:8];
    assign s3 = x[14:12];
    assign u = x[17:15];
    assign st = x[23:16];

    function automatic logic [11:0] take_w(input w_t a);
        return a;
    endfunction
    function automatic w_t give_w(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic w_t both_w(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction
    function automatic logic [2:0] take_n(input n_t a);
        return a;
    endfunction
    function automatic n_t give_n(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic n_t both_n(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction
    function automatic logic [7:0] take_t(input t_t a);
        return a;
    endfunction
    function automatic t_t give_t(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic t_t both_t(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction
    function automatic logic [15:0] take_a(input pa_t a);
        return a;
    endfunction
    function automatic pa_t give_a(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic pa_t both_a(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction
    function automatic logic [7:0] take_u(input un_t a);
        return a;
    endfunction
    function automatic un_t give_u(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic un_t both_u(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction
    function automatic logic [11:0] take_v(input vec_t a);
        return a;
    endfunction
    function automatic vec_t give_v(input logic c, c2, input logic signed [3:0] s, s4,
                                  input logic signed [2:0] s3, input logic [2:0] u);
        return c ? (c2 ? s3 : s) : u;
    endfunction
    function automatic vec_t both_v(input logic c, input logic signed [3:0] s, s4);
        return (c ? s : s4);
    endfunction

    w_t w_mix_p, w_mix_q;
    w_t w_sg_p, w_sg_q;
    w_t w_nest_p, w_nest_q;
    w_t w_snest_p, w_snest_q;
    w_t w_st_p, w_st_q;
    w_t w_lit_p, w_lit_q;
    w_t w_fill_p, w_fill_q;
    w_t w_ret, w_both;
    typedef struct packed {logic z; w_t m, n; logic y;} w_box_t;
    w_box_t w_box;
    w_t w_list [0:1];
    localparam w_t K_w_mix0 = 1'b0 ? KS : KU;
    localparam w_t K_w_mix1 = 1'b1 ? KS : KU;
    localparam w_t K_w_sg0 = 1'b0 ? KS : KS4;
    localparam w_t K_w_sg1 = 1'b1 ? KS : KS4;
    localparam w_t K_w_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam w_t K_w_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam w_t K_w_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam w_t K_w_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam w_t K_w_st0 = 1'b0 ? KST : KS;
    localparam w_t K_w_st1 = 1'b1 ? KST : KS;
    localparam w_t K_w_lit0 = 1'b0 ? KS : 4'd3;
    localparam w_t K_w_lit1 = 1'b1 ? KS : 4'd3;
    localparam w_t K_w_fill0 = 1'b0 ? 40'('1) : KS;
    localparam w_t K_w_fill1 = 1'b1 ? 40'('1) : KS;
    n_t n_mix_p, n_mix_q;
    n_t n_sg_p, n_sg_q;
    n_t n_nest_p, n_nest_q;
    n_t n_snest_p, n_snest_q;
    n_t n_st_p, n_st_q;
    n_t n_lit_p, n_lit_q;
    n_t n_fill_p, n_fill_q;
    n_t n_ret, n_both;
    typedef struct packed {logic z; n_t m, n; logic y;} n_box_t;
    n_box_t n_box;
    n_t n_list [0:1];
    localparam n_t K_n_mix0 = 1'b0 ? KS : KU;
    localparam n_t K_n_mix1 = 1'b1 ? KS : KU;
    localparam n_t K_n_sg0 = 1'b0 ? KS : KS4;
    localparam n_t K_n_sg1 = 1'b1 ? KS : KS4;
    localparam n_t K_n_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam n_t K_n_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam n_t K_n_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam n_t K_n_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam n_t K_n_st0 = 1'b0 ? KST : KS;
    localparam n_t K_n_st1 = 1'b1 ? KST : KS;
    localparam n_t K_n_lit0 = 1'b0 ? KS : 4'd3;
    localparam n_t K_n_lit1 = 1'b1 ? KS : 4'd3;
    localparam n_t K_n_fill0 = 1'b0 ? 40'('1) : KS;
    localparam n_t K_n_fill1 = 1'b1 ? 40'('1) : KS;
    t_t t_mix_p, t_mix_q;
    t_t t_sg_p, t_sg_q;
    t_t t_nest_p, t_nest_q;
    t_t t_snest_p, t_snest_q;
    t_t t_st_p, t_st_q;
    t_t t_lit_p, t_lit_q;
    t_t t_fill_p, t_fill_q;
    t_t t_ret, t_both;
    typedef struct packed {logic z; t_t m, n; logic y;} t_box_t;
    t_box_t t_box;
    t_t t_list [0:1];
    localparam t_t K_t_mix0 = 1'b0 ? KS : KU;
    localparam t_t K_t_mix1 = 1'b1 ? KS : KU;
    localparam t_t K_t_sg0 = 1'b0 ? KS : KS4;
    localparam t_t K_t_sg1 = 1'b1 ? KS : KS4;
    localparam t_t K_t_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam t_t K_t_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam t_t K_t_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam t_t K_t_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam t_t K_t_st0 = 1'b0 ? KST : KS;
    localparam t_t K_t_st1 = 1'b1 ? KST : KS;
    localparam t_t K_t_lit0 = 1'b0 ? KS : 4'd3;
    localparam t_t K_t_lit1 = 1'b1 ? KS : 4'd3;
    localparam t_t K_t_fill0 = 1'b0 ? 40'('1) : KS;
    localparam t_t K_t_fill1 = 1'b1 ? 40'('1) : KS;
    pa_t a_mix_p, a_mix_q;
    pa_t a_sg_p, a_sg_q;
    pa_t a_nest_p, a_nest_q;
    pa_t a_snest_p, a_snest_q;
    pa_t a_st_p, a_st_q;
    pa_t a_lit_p, a_lit_q;
    pa_t a_fill_p, a_fill_q;
    pa_t a_ret, a_both;
    typedef struct packed {logic z; pa_t m, n; logic y;} a_box_t;
    a_box_t a_box;
    pa_t a_list [0:1];
    localparam pa_t K_a_mix0 = 1'b0 ? KS : KU;
    localparam pa_t K_a_mix1 = 1'b1 ? KS : KU;
    localparam pa_t K_a_sg0 = 1'b0 ? KS : KS4;
    localparam pa_t K_a_sg1 = 1'b1 ? KS : KS4;
    localparam pa_t K_a_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam pa_t K_a_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam pa_t K_a_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam pa_t K_a_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam pa_t K_a_st0 = 1'b0 ? KST : KS;
    localparam pa_t K_a_st1 = 1'b1 ? KST : KS;
    localparam pa_t K_a_lit0 = 1'b0 ? KS : 4'd3;
    localparam pa_t K_a_lit1 = 1'b1 ? KS : 4'd3;
    localparam pa_t K_a_fill0 = 1'b0 ? 40'('1) : KS;
    localparam pa_t K_a_fill1 = 1'b1 ? 40'('1) : KS;
    un_t u_mix_p, u_mix_q;
    un_t u_sg_p, u_sg_q;
    un_t u_nest_p, u_nest_q;
    un_t u_snest_p, u_snest_q;
    un_t u_st_p, u_st_q;
    un_t u_lit_p, u_lit_q;
    un_t u_fill_p, u_fill_q;
    un_t u_ret, u_both;
    typedef struct packed {logic z; un_t m, n; logic y;} u_box_t;
    u_box_t u_box;
    un_t u_list [0:1];
    localparam un_t K_u_mix0 = 1'b0 ? KS : KU;
    localparam un_t K_u_mix1 = 1'b1 ? KS : KU;
    localparam un_t K_u_sg0 = 1'b0 ? KS : KS4;
    localparam un_t K_u_sg1 = 1'b1 ? KS : KS4;
    localparam un_t K_u_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam un_t K_u_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam un_t K_u_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam un_t K_u_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam un_t K_u_st0 = 1'b0 ? KST : KS;
    localparam un_t K_u_st1 = 1'b1 ? KST : KS;
    localparam un_t K_u_lit0 = 1'b0 ? KS : 4'd3;
    localparam un_t K_u_lit1 = 1'b1 ? KS : 4'd3;
    localparam un_t K_u_fill0 = 1'b0 ? 40'('1) : KS;
    localparam un_t K_u_fill1 = 1'b1 ? 40'('1) : KS;
    vec_t v_mix_p, v_mix_q;
    vec_t v_sg_p, v_sg_q;
    vec_t v_nest_p, v_nest_q;
    vec_t v_snest_p, v_snest_q;
    vec_t v_st_p, v_st_q;
    vec_t v_lit_p, v_lit_q;
    vec_t v_fill_p, v_fill_q;
    vec_t v_ret, v_both;
    typedef struct packed {logic z; vec_t m, n; logic y;} v_box_t;
    v_box_t v_box;
    vec_t v_list [0:1];
    localparam vec_t K_v_mix0 = 1'b0 ? KS : KU;
    localparam vec_t K_v_mix1 = 1'b1 ? KS : KU;
    localparam vec_t K_v_sg0 = 1'b0 ? KS : KS4;
    localparam vec_t K_v_sg1 = 1'b1 ? KS : KS4;
    localparam vec_t K_v_nest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KU;
    localparam vec_t K_v_nest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KU;
    localparam vec_t K_v_snest0 = 1'b0 ? (1'b0 ? KS3 : KS) : KS4;
    localparam vec_t K_v_snest1 = 1'b1 ? (1'b1 ? KS3 : KS) : KS4;
    localparam vec_t K_v_st0 = 1'b0 ? KST : KS;
    localparam vec_t K_v_st1 = 1'b1 ? KST : KS;
    localparam vec_t K_v_lit0 = 1'b0 ? KS : 4'd3;
    localparam vec_t K_v_lit1 = 1'b1 ? KS : 4'd3;
    localparam vec_t K_v_fill0 = 1'b0 ? 40'('1) : KS;
    localparam vec_t K_v_fill1 = 1'b1 ? 40'('1) : KS;

    assign w_mix_p = c ? s : u;
    assign w_mix_q = (c ? s : u);
    logic [11:0] w_mix_o, w_mix_f;
    type_d_cond_packed_w w_mix_i(.i(c ? s : u), .o(w_mix_o));
    assign w_mix_f = take_w(c ? s : u);
    assign w_sg_p = c ? s : s4;
    assign w_sg_q = (c ? s : s4);
    logic [11:0] w_sg_o, w_sg_f;
    type_d_cond_packed_w w_sg_i(.i(c ? s : s4), .o(w_sg_o));
    assign w_sg_f = take_w(c ? s : s4);
    assign w_nest_p = c ? (c2 ? s3 : s) : u;
    assign w_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [11:0] w_nest_o, w_nest_f;
    type_d_cond_packed_w w_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(w_nest_o));
    assign w_nest_f = take_w(c ? (c2 ? s3 : s) : u);
    assign w_snest_p = c ? (c2 ? s3 : s) : s4;
    assign w_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [11:0] w_snest_o, w_snest_f;
    type_d_cond_packed_w w_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(w_snest_o));
    assign w_snest_f = take_w(c ? (c2 ? s3 : s) : s4);
    assign w_st_p = c ? st : s;
    assign w_st_q = (c ? st : s);
    logic [11:0] w_st_o, w_st_f;
    type_d_cond_packed_w w_st_i(.i(c ? st : s), .o(w_st_o));
    assign w_st_f = take_w(c ? st : s);
    assign w_lit_p = c ? s : 4'd3;
    assign w_lit_q = (c ? s : 4'd3);
    logic [11:0] w_lit_o, w_lit_f;
    type_d_cond_packed_w w_lit_i(.i(c ? s : 4'd3), .o(w_lit_o));
    assign w_lit_f = take_w(c ? s : 4'd3);
    assign w_fill_p = c ? 40'('1) : s;
    assign w_fill_q = (c ? 40'('1) : s);
    logic [11:0] w_fill_o, w_fill_f;
    type_d_cond_packed_w w_fill_i(.i(c ? 40'('1) : s), .o(w_fill_o));
    assign w_fill_f = take_w(c ? 40'('1) : s);
    assign w_ret = give_w(c, c2, s, s4, s3, u);
    assign w_both = both_w(c, s, s4);
    assign w_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign w_list = '{default: c ? st : s};
    assign n_mix_p = c ? s : u;
    assign n_mix_q = (c ? s : u);
    logic [2:0] n_mix_o, n_mix_f;
    type_d_cond_packed_n n_mix_i(.i(c ? s : u), .o(n_mix_o));
    assign n_mix_f = take_n(c ? s : u);
    assign n_sg_p = c ? s : s4;
    assign n_sg_q = (c ? s : s4);
    logic [2:0] n_sg_o, n_sg_f;
    type_d_cond_packed_n n_sg_i(.i(c ? s : s4), .o(n_sg_o));
    assign n_sg_f = take_n(c ? s : s4);
    assign n_nest_p = c ? (c2 ? s3 : s) : u;
    assign n_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [2:0] n_nest_o, n_nest_f;
    type_d_cond_packed_n n_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(n_nest_o));
    assign n_nest_f = take_n(c ? (c2 ? s3 : s) : u);
    assign n_snest_p = c ? (c2 ? s3 : s) : s4;
    assign n_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [2:0] n_snest_o, n_snest_f;
    type_d_cond_packed_n n_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(n_snest_o));
    assign n_snest_f = take_n(c ? (c2 ? s3 : s) : s4);
    assign n_st_p = c ? st : s;
    assign n_st_q = (c ? st : s);
    logic [2:0] n_st_o, n_st_f;
    type_d_cond_packed_n n_st_i(.i(c ? st : s), .o(n_st_o));
    assign n_st_f = take_n(c ? st : s);
    assign n_lit_p = c ? s : 4'd3;
    assign n_lit_q = (c ? s : 4'd3);
    logic [2:0] n_lit_o, n_lit_f;
    type_d_cond_packed_n n_lit_i(.i(c ? s : 4'd3), .o(n_lit_o));
    assign n_lit_f = take_n(c ? s : 4'd3);
    assign n_fill_p = c ? 40'('1) : s;
    assign n_fill_q = (c ? 40'('1) : s);
    logic [2:0] n_fill_o, n_fill_f;
    type_d_cond_packed_n n_fill_i(.i(c ? 40'('1) : s), .o(n_fill_o));
    assign n_fill_f = take_n(c ? 40'('1) : s);
    assign n_ret = give_n(c, c2, s, s4, s3, u);
    assign n_both = both_n(c, s, s4);
    assign n_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign n_list = '{default: c ? st : s};
    assign t_mix_p = c ? s : u;
    assign t_mix_q = (c ? s : u);
    logic [7:0] t_mix_o, t_mix_f;
    type_d_cond_packed_t t_mix_i(.i(c ? s : u), .o(t_mix_o));
    assign t_mix_f = take_t(c ? s : u);
    assign t_sg_p = c ? s : s4;
    assign t_sg_q = (c ? s : s4);
    logic [7:0] t_sg_o, t_sg_f;
    type_d_cond_packed_t t_sg_i(.i(c ? s : s4), .o(t_sg_o));
    assign t_sg_f = take_t(c ? s : s4);
    assign t_nest_p = c ? (c2 ? s3 : s) : u;
    assign t_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [7:0] t_nest_o, t_nest_f;
    type_d_cond_packed_t t_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(t_nest_o));
    assign t_nest_f = take_t(c ? (c2 ? s3 : s) : u);
    assign t_snest_p = c ? (c2 ? s3 : s) : s4;
    assign t_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [7:0] t_snest_o, t_snest_f;
    type_d_cond_packed_t t_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(t_snest_o));
    assign t_snest_f = take_t(c ? (c2 ? s3 : s) : s4);
    assign t_st_p = c ? st : s;
    assign t_st_q = (c ? st : s);
    logic [7:0] t_st_o, t_st_f;
    type_d_cond_packed_t t_st_i(.i(c ? st : s), .o(t_st_o));
    assign t_st_f = take_t(c ? st : s);
    assign t_lit_p = c ? s : 4'd3;
    assign t_lit_q = (c ? s : 4'd3);
    logic [7:0] t_lit_o, t_lit_f;
    type_d_cond_packed_t t_lit_i(.i(c ? s : 4'd3), .o(t_lit_o));
    assign t_lit_f = take_t(c ? s : 4'd3);
    assign t_fill_p = c ? 40'('1) : s;
    assign t_fill_q = (c ? 40'('1) : s);
    logic [7:0] t_fill_o, t_fill_f;
    type_d_cond_packed_t t_fill_i(.i(c ? 40'('1) : s), .o(t_fill_o));
    assign t_fill_f = take_t(c ? 40'('1) : s);
    assign t_ret = give_t(c, c2, s, s4, s3, u);
    assign t_both = both_t(c, s, s4);
    assign t_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign t_list = '{default: c ? st : s};
    assign a_mix_p = c ? s : u;
    assign a_mix_q = (c ? s : u);
    logic [15:0] a_mix_o, a_mix_f;
    type_d_cond_packed_a a_mix_i(.i(c ? s : u), .o(a_mix_o));
    assign a_mix_f = take_a(c ? s : u);
    assign a_sg_p = c ? s : s4;
    assign a_sg_q = (c ? s : s4);
    logic [15:0] a_sg_o, a_sg_f;
    type_d_cond_packed_a a_sg_i(.i(c ? s : s4), .o(a_sg_o));
    assign a_sg_f = take_a(c ? s : s4);
    assign a_nest_p = c ? (c2 ? s3 : s) : u;
    assign a_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [15:0] a_nest_o, a_nest_f;
    type_d_cond_packed_a a_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(a_nest_o));
    assign a_nest_f = take_a(c ? (c2 ? s3 : s) : u);
    assign a_snest_p = c ? (c2 ? s3 : s) : s4;
    assign a_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [15:0] a_snest_o, a_snest_f;
    type_d_cond_packed_a a_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(a_snest_o));
    assign a_snest_f = take_a(c ? (c2 ? s3 : s) : s4);
    assign a_st_p = c ? st : s;
    assign a_st_q = (c ? st : s);
    logic [15:0] a_st_o, a_st_f;
    type_d_cond_packed_a a_st_i(.i(c ? st : s), .o(a_st_o));
    assign a_st_f = take_a(c ? st : s);
    assign a_lit_p = c ? s : 4'd3;
    assign a_lit_q = (c ? s : 4'd3);
    logic [15:0] a_lit_o, a_lit_f;
    type_d_cond_packed_a a_lit_i(.i(c ? s : 4'd3), .o(a_lit_o));
    assign a_lit_f = take_a(c ? s : 4'd3);
    assign a_fill_p = c ? 40'('1) : s;
    assign a_fill_q = (c ? 40'('1) : s);
    logic [15:0] a_fill_o, a_fill_f;
    type_d_cond_packed_a a_fill_i(.i(c ? 40'('1) : s), .o(a_fill_o));
    assign a_fill_f = take_a(c ? 40'('1) : s);
    assign a_ret = give_a(c, c2, s, s4, s3, u);
    assign a_both = both_a(c, s, s4);
    assign a_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign a_list = '{default: c ? st : s};
    assign u_mix_p = c ? s : u;
    assign u_mix_q = (c ? s : u);
    logic [7:0] u_mix_o, u_mix_f;
    type_d_cond_packed_u u_mix_i(.i(c ? s : u), .o(u_mix_o));
    assign u_mix_f = take_u(c ? s : u);
    assign u_sg_p = c ? s : s4;
    assign u_sg_q = (c ? s : s4);
    logic [7:0] u_sg_o, u_sg_f;
    type_d_cond_packed_u u_sg_i(.i(c ? s : s4), .o(u_sg_o));
    assign u_sg_f = take_u(c ? s : s4);
    assign u_nest_p = c ? (c2 ? s3 : s) : u;
    assign u_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [7:0] u_nest_o, u_nest_f;
    type_d_cond_packed_u u_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(u_nest_o));
    assign u_nest_f = take_u(c ? (c2 ? s3 : s) : u);
    assign u_snest_p = c ? (c2 ? s3 : s) : s4;
    assign u_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [7:0] u_snest_o, u_snest_f;
    type_d_cond_packed_u u_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(u_snest_o));
    assign u_snest_f = take_u(c ? (c2 ? s3 : s) : s4);
    assign u_st_p = c ? st : s;
    assign u_st_q = (c ? st : s);
    logic [7:0] u_st_o, u_st_f;
    type_d_cond_packed_u u_st_i(.i(c ? st : s), .o(u_st_o));
    assign u_st_f = take_u(c ? st : s);
    assign u_lit_p = c ? s : 4'd3;
    assign u_lit_q = (c ? s : 4'd3);
    logic [7:0] u_lit_o, u_lit_f;
    type_d_cond_packed_u u_lit_i(.i(c ? s : 4'd3), .o(u_lit_o));
    assign u_lit_f = take_u(c ? s : 4'd3);
    assign u_fill_p = c ? 40'('1) : s;
    assign u_fill_q = (c ? 40'('1) : s);
    logic [7:0] u_fill_o, u_fill_f;
    type_d_cond_packed_u u_fill_i(.i(c ? 40'('1) : s), .o(u_fill_o));
    assign u_fill_f = take_u(c ? 40'('1) : s);
    assign u_ret = give_u(c, c2, s, s4, s3, u);
    assign u_both = both_u(c, s, s4);
    assign u_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign u_list = '{default: c ? st : s};
    assign v_mix_p = c ? s : u;
    assign v_mix_q = (c ? s : u);
    logic [11:0] v_mix_o, v_mix_f;
    type_d_cond_packed_v v_mix_i(.i(c ? s : u), .o(v_mix_o));
    assign v_mix_f = take_v(c ? s : u);
    assign v_sg_p = c ? s : s4;
    assign v_sg_q = (c ? s : s4);
    logic [11:0] v_sg_o, v_sg_f;
    type_d_cond_packed_v v_sg_i(.i(c ? s : s4), .o(v_sg_o));
    assign v_sg_f = take_v(c ? s : s4);
    assign v_nest_p = c ? (c2 ? s3 : s) : u;
    assign v_nest_q = (c ? (c2 ? s3 : s) : u);
    logic [11:0] v_nest_o, v_nest_f;
    type_d_cond_packed_v v_nest_i(.i(c ? (c2 ? s3 : s) : u), .o(v_nest_o));
    assign v_nest_f = take_v(c ? (c2 ? s3 : s) : u);
    assign v_snest_p = c ? (c2 ? s3 : s) : s4;
    assign v_snest_q = (c ? (c2 ? s3 : s) : s4);
    logic [11:0] v_snest_o, v_snest_f;
    type_d_cond_packed_v v_snest_i(.i(c ? (c2 ? s3 : s) : s4), .o(v_snest_o));
    assign v_snest_f = take_v(c ? (c2 ? s3 : s) : s4);
    assign v_st_p = c ? st : s;
    assign v_st_q = (c ? st : s);
    logic [11:0] v_st_o, v_st_f;
    type_d_cond_packed_v v_st_i(.i(c ? st : s), .o(v_st_o));
    assign v_st_f = take_v(c ? st : s);
    assign v_lit_p = c ? s : 4'd3;
    assign v_lit_q = (c ? s : 4'd3);
    logic [11:0] v_lit_o, v_lit_f;
    type_d_cond_packed_v v_lit_i(.i(c ? s : 4'd3), .o(v_lit_o));
    assign v_lit_f = take_v(c ? s : 4'd3);
    assign v_fill_p = c ? 40'('1) : s;
    assign v_fill_q = (c ? 40'('1) : s);
    logic [11:0] v_fill_o, v_fill_f;
    type_d_cond_packed_v v_fill_i(.i(c ? 40'('1) : s), .o(v_fill_o));
    assign v_fill_f = take_v(c ? 40'('1) : s);
    assign v_ret = give_v(c, c2, s, s4, s3, u);
    assign v_both = both_v(c, s, s4);
    assign v_box = '{z: 1'b1, m: c ? s : u, n: (c ? s : s4), y: 1'b0};
    assign v_list = '{default: c ? st : s};

    wire [2843:0] result = {
        w_mix_p, w_mix_q, w_mix_o, w_mix_f, w_sg_p, w_sg_q,
        w_sg_o, w_sg_f, w_nest_p, w_nest_q, w_nest_o, w_nest_f,
        w_snest_p, w_snest_q, w_snest_o, w_snest_f, w_st_p, w_st_q,
        w_st_o, w_st_f, w_lit_p, w_lit_q, w_lit_o, w_lit_f,
        w_fill_p, w_fill_q, w_fill_o, w_fill_f, w_ret, w_both,
        w_box, w_list[0], w_list[1], K_w_mix0, K_w_mix1, K_w_sg0,
        K_w_sg1, K_w_nest0, K_w_nest1, K_w_snest0, K_w_snest1, K_w_st0,
        K_w_st1, K_w_lit0, K_w_lit1, K_w_fill0, K_w_fill1, n_mix_p,
        n_mix_q, n_mix_o, n_mix_f, n_sg_p, n_sg_q, n_sg_o,
        n_sg_f, n_nest_p, n_nest_q, n_nest_o, n_nest_f, n_snest_p,
        n_snest_q, n_snest_o, n_snest_f, n_st_p, n_st_q, n_st_o,
        n_st_f, n_lit_p, n_lit_q, n_lit_o, n_lit_f, n_fill_p,
        n_fill_q, n_fill_o, n_fill_f, n_ret, n_both, n_box,
        n_list[0], n_list[1], K_n_mix0, K_n_mix1, K_n_sg0, K_n_sg1,
        K_n_nest0, K_n_nest1, K_n_snest0, K_n_snest1, K_n_st0, K_n_st1,
        K_n_lit0, K_n_lit1, K_n_fill0, K_n_fill1, t_mix_p, t_mix_q,
        t_mix_o, t_mix_f, t_sg_p, t_sg_q, t_sg_o, t_sg_f,
        t_nest_p, t_nest_q, t_nest_o, t_nest_f, t_snest_p, t_snest_q,
        t_snest_o, t_snest_f, t_st_p, t_st_q, t_st_o, t_st_f,
        t_lit_p, t_lit_q, t_lit_o, t_lit_f, t_fill_p, t_fill_q,
        t_fill_o, t_fill_f, t_ret, t_both, t_box, t_list[0],
        t_list[1], K_t_mix0, K_t_mix1, K_t_sg0, K_t_sg1, K_t_nest0,
        K_t_nest1, K_t_snest0, K_t_snest1, K_t_st0, K_t_st1, K_t_lit0,
        K_t_lit1, K_t_fill0, K_t_fill1, a_mix_p, a_mix_q, a_mix_o,
        a_mix_f, a_sg_p, a_sg_q, a_sg_o, a_sg_f, a_nest_p,
        a_nest_q, a_nest_o, a_nest_f, a_snest_p, a_snest_q, a_snest_o,
        a_snest_f, a_st_p, a_st_q, a_st_o, a_st_f, a_lit_p,
        a_lit_q, a_lit_o, a_lit_f, a_fill_p, a_fill_q, a_fill_o,
        a_fill_f, a_ret, a_both, a_box, a_list[0], a_list[1],
        K_a_mix0, K_a_mix1, K_a_sg0, K_a_sg1, K_a_nest0, K_a_nest1,
        K_a_snest0, K_a_snest1, K_a_st0, K_a_st1, K_a_lit0, K_a_lit1,
        K_a_fill0, K_a_fill1, u_mix_p, u_mix_q, u_mix_o, u_mix_f,
        u_sg_p, u_sg_q, u_sg_o, u_sg_f, u_nest_p, u_nest_q,
        u_nest_o, u_nest_f, u_snest_p, u_snest_q, u_snest_o, u_snest_f,
        u_st_p, u_st_q, u_st_o, u_st_f, u_lit_p, u_lit_q,
        u_lit_o, u_lit_f, u_fill_p, u_fill_q, u_fill_o, u_fill_f,
        u_ret, u_both, u_box, u_list[0], u_list[1], K_u_mix0,
        K_u_mix1, K_u_sg0, K_u_sg1, K_u_nest0, K_u_nest1, K_u_snest0,
        K_u_snest1, K_u_st0, K_u_st1, K_u_lit0, K_u_lit1, K_u_fill0,
        K_u_fill1, v_mix_p, v_mix_q, v_mix_o, v_mix_f, v_sg_p,
        v_sg_q, v_sg_o, v_sg_f, v_nest_p, v_nest_q, v_nest_o,
        v_nest_f, v_snest_p, v_snest_q, v_snest_o, v_snest_f, v_st_p,
        v_st_q, v_st_o, v_st_f, v_lit_p, v_lit_q, v_lit_o,
        v_lit_f, v_fill_p, v_fill_q, v_fill_o, v_fill_f, v_ret,
        v_both, v_box, v_list[0], v_list[1], K_v_mix0, K_v_mix1,
        K_v_sg0, K_v_sg1, K_v_nest0, K_v_nest1, K_v_snest0, K_v_snest1,
        K_v_st0, K_v_st1, K_v_lit0, K_v_lit1, K_v_fill0, K_v_fill1};
    /* verilator lint_on WIDTH */

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= '0;
        else y <= result;
    always_ff @(posedge clk) z <= result;
endmodule
