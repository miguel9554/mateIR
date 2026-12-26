/* verilator lint_off WIDTH */
package type_d_cond_matrix_pkg;
    typedef struct packed {logic [3:0] a, b;} t_t;
    typedef struct packed {logic [1:0] x; logic [5:0] w;} o_t;
    typedef struct packed {logic signed [3:0] b; logic [3:0] a;} r_t;
    typedef struct packed {logic [3:0] h; logic [7:0] l;} w_t;
    typedef struct packed {t_t p, q;} pair_t;
    typedef union packed {logic [7:0] v; t_t p;} un_t;
    typedef logic [7:0] vec_t;
    typedef logic signed [7:0] sgn_t;
    typedef enum logic [7:0] {N0, N1, N2} en8_t;
    typedef enum logic [1:0] {E0, E1, E2, E3} en_t;
    typedef enum logic [1:0] {F0, F1, F2, F3} fn_t;
    typedef struct packed {en_t e; logic [5:0] v;} se_t;
    typedef struct packed {fn_t e; logic [5:0] v;} sf_t;
    typedef struct packed {logic [1:0] e; logic [5:0] v;} sl_t;
endpackage

module type_d_cond_matrix_port #(parameter type T = logic) (input T i, output logic [7:0] o);
    assign o = i;
endmodule

// One form of `?:` in every context. The parts of the row, MSB first: a target of the same width,
// always_comb with if, a wider struct, a wider vector (over 32 bits), a port, a width cast to the
// same width, one to a larger width, a concatenation and an operand of +.
`define ROW(n, e) \
    T same_``n, proc_``n; \
    w_t wide_``n; \
    logic [39:0] vec_``n; \
    logic [7:0] port_``n; \
    assign same_``n = e; \
    assign wide_``n = e; \
    assign vec_``n = e; \
    always_comb begin \
        proc_``n = z; \
        if (c2) proc_``n = e; \
    end \
    type_d_cond_matrix_port #(.T(T)) port_``n``_u(.i(e), .o(port_``n)); \
    assign o[n * 128 +: 128] = {same_``n, proc_``n, wide_``n, vec_``n, port_``n, \
                                 8'(e), 12'(e), {e, 4'h5}, (e) + 12'd1, 8'h00};

// Arm kinds: x and z are of type A, y of type B; T is the target type.
module type_d_cond_matrix_cell import type_d_cond_matrix_pkg::*;
    #(parameter type A = logic, parameter type B = logic, parameter type T = logic)
    (input logic c, c2, input logic [7:0] vx, vy, vz, output logic [1919:0] o);
    A x, z;
    B y;
    assign x = A'(vx);
    assign y = B'(vy);
    assign z = A'(vz);
    `ROW(0, c ? x : y)  // plain
    `ROW(1, (c ? (x) : (y)))  // parenthesized
    `ROW(2, c ? ~x : y)
    `ROW(3, c ? +x : y)
    `ROW(4, c ? (x & z) : y)
    `ROW(5, c ? x | z : y)
    `ROW(6, (c ? x ^ z : y))
    `ROW(7, c ? x << 1 : y)
    `ROW(8, c ? x + z : y)  // carry into a wider context
    `ROW(9, c ? (x + z) >> 1 : y)
    `ROW(10, c ? x : (c2 ? y : z))  // nested
    `ROW(11, c ? x : (c2 ? y | z : z))
    `ROW(12, c ? x : 8'h9a)  // literal
    `ROW(13, c ? '1 : y)  // fills the context
    `ROW(14, c ? '1 : (c2 ? '0 : x))
endmodule

module type_d_cond_matrix_type #(parameter type T = logic) (input logic c, input T a, b, output T q);
    assign q = c ? a : b;
endmodule

interface type_d_cond_matrix_if;
    type_d_cond_matrix_pkg::en_t v;
    modport s(input v);
endinterface

module type_d_cond_matrix_bus(type_d_cond_matrix_if.s i, input logic c, output type_d_cond_matrix_pkg::en_t o);
    assign o = c ? i.v : type_d_cond_matrix_pkg::E3;
endmodule

module type_d_cond_matrix_star import type_d_cond_matrix_pkg::*;
    (input t_t s1, input type_d_cond_matrix_pkg::t_t s2, input logic c, output t_t star);
    assign star = c ? s1 : s2;
endmodule

// Single cases: enums, constants, member layouts, signs and comparisons.
module type_d_cond_matrix_cases import type_d_cond_matrix_pkg::*;
    (input logic c, c2, input logic [7:0] a, b, d, output logic [372:0] o);
    localparam t_t K = 8'ha6;
    t_t s1, s2, s3;
    en_t e1, e2, e3;
    logic signed [3:0] g;
    logic [2:0] u;
    se_t se1;
    sf_t sf1;
    sl_t sl1;
    r_t r1;
    t_t [1:0] pa1;
    r_t [1:0] pa2;
    assign s1 = a;
    assign s2 = b;
    assign s3 = d;
    assign e1 = en_t'(a[1:0]);
    assign e2 = en_t'(b[1:0]);
    assign e3 = en_t'(d[1:0]);
    assign g = a[3:0];
    assign u = b[2:0];
    assign se1 = a;
    assign sf1 = b;
    assign sl1 = b;
    assign r1 = b;
    assign pa1 = {a, b};
    assign pa2 = {b, d};

    t_t carry_shr;
    assign carry_shr = c ? (a + b) >> 1 : d;
    w_t carry;
    assign carry = c ? a + b : d;
    t_t const_arm;
    assign const_arm = c ? K : s1;
    logic [7:0] const_cast;
    assign const_cast = 8'(c ? s1 : K);
    logic [7:0] const_sgn;
    assign const_sgn = 8'(c ? K : g);
    logic [7:0] en_add;
    assign en_add = c ? e1 + e2 : e3;
    en_t en_same;
    assign en_same = c ? e1 : (c2 ? e2 : e3);
    en_t en_member;
    assign en_member = c ? E1 : (c2 ? E2 : e3);
    se_t en_item;
    assign en_item = '{e: c ? e1 : (c2 ? E2 : e3), v: a[5:0]};
    logic [15:0] en_wide;
    assign en_wide = (c ? e1 : e2) + 8'd255;
    t_t fill_g;
    assign fill_g = c ? '1 : g;
    w_t fill_nest;
    assign fill_nest = c ? '1 : (c2 ? '0 : s1);
    logic [39:0] fill_40;
    assign fill_40 = c ? '1 : (c2 ? '0 : g);
    t_t [1:0] arr;
    assign arr = c ? pa1 : pa2;
    o_t enum_layout;
    assign enum_layout = c ? se1 : sf1;
    logic [11:0] enum_layout_cat;
    assign enum_layout_cat = {c ? se1 : sf1, 4'h3};
    se_t enum_or_logic;
    assign enum_or_logic = c ? sl1 : se1;
    t_t order_t;
    assign order_t = c ? s1 : r1;
    r_t order_r;
    assign order_r = c ? s1 : r1;
    o_t order_o;
    assign order_o = c ? r1 : s1;
    logic [15:0] operands;
    assign operands = (c ? g : u) + (c2 ? g : g);
    logic [2:0] compare;
    assign compare = {(c ? g : g) < $signed(b), (c ? s1 : s2) == s3, (c ? g : u) < $signed(b)};
    t_t mixed_sign;
    assign mixed_sign = c ? g : u;
    t_t mixed_sign_paren;
    assign mixed_sign_paren = (c ? g : u);
    pair_t mixed_sign_item;
    assign mixed_sign_item = '{p: c ? g : u, q: (c ? g : u)};
    w_t sgn;
    assign sgn = c ? $signed(a) : $signed(b[3:0]);
    w_t sgn_mix;
    assign sgn_mix = c ? $signed(a) : (c2 ? g : u);
    logic [7:0] add_vec;
    assign add_vec = c ? s1 + s2 : s3;
    w_t add_wide;
    assign add_wide = c ? (s1 + s2) : s3;
    logic [15:0] and_sum;
    assign and_sum = (c ? s1 & s2 : s3) + 8'd1;
    logic [11:0] and_cat;
    assign and_cat = {c ? s1 & s2 : s3, 4'h5};
    logic [27:0] casts;
    assign casts = {vec_t'(c ? s1 : s2), $unsigned(c ? s1 : s2), 12'(c ? s1 : g)};

    en_t en_type, en_bus;
    type_d_cond_matrix_type #(.T(en_t)) type_u(.c, .a(e1), .b(e2), .q(en_type));
    type_d_cond_matrix_if bus();
    assign bus.v = e1;
    type_d_cond_matrix_bus bus_u(.i(bus), .c, .o(en_bus));
    t_t star;
    type_d_cond_matrix_star star_u(.*);

    typedef en_t local_t;
    local_t en_local;
    assign en_local = c ? type_d_cond_matrix_pkg::E1 : e1;

    assign o = {en_type, en_bus, star, en_local,
                carry_shr, carry, const_arm, const_cast, const_sgn, en_add,
                en_same, en_member, en_item, en_wide, fill_g, fill_nest, fill_40,
                arr, enum_layout, enum_layout_cat, enum_or_logic, order_t,
                order_r, order_o, operands, compare, mixed_sign, mixed_sign_paren,
                mixed_sign_item, sgn, sgn_mix, add_vec, add_wide, and_sum,
                and_cat, casts};
endmodule

module type_d_cond_matrix import type_d_cond_matrix_pkg::*;
    (input logic clk, rst_n, c, c2, input logic [7:0] a, b, d,
     output logic [1919:0] tt, to, tv, tg, vg, gg, ee, uu, ut,
     output logic [372:0] cases);
    logic [1919:0] tt_d;
    logic [1919:0] to_d;
    logic [1919:0] tv_d;
    logic [1919:0] tg_d;
    logic [1919:0] vg_d;
    logic [1919:0] gg_d;
    logic [1919:0] ee_d;
    logic [1919:0] uu_d;
    logic [1919:0] ut_d;
    logic [372:0] cases_d;

    type_d_cond_matrix_cell #(.A(t_t), .B(t_t), .T(t_t)) tt_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(tt_d));
    type_d_cond_matrix_cell #(.A(t_t), .B(o_t), .T(o_t)) to_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(to_d));
    type_d_cond_matrix_cell #(.A(t_t), .B(vec_t), .T(t_t)) tv_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(tv_d));
    type_d_cond_matrix_cell #(.A(t_t), .B(sgn_t), .T(t_t)) tg_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(tg_d));
    type_d_cond_matrix_cell #(.A(vec_t), .B(sgn_t), .T(vec_t)) vg_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(vg_d));
    type_d_cond_matrix_cell #(.A(sgn_t), .B(sgn_t), .T(sgn_t)) gg_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(gg_d));
    type_d_cond_matrix_cell #(.A(en8_t), .B(en8_t), .T(vec_t)) ee_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(ee_d));
    type_d_cond_matrix_cell #(.A(un_t), .B(un_t), .T(un_t)) uu_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(uu_d));
    type_d_cond_matrix_cell #(.A(un_t), .B(t_t), .T(un_t)) ut_u(.c, .c2, .vx(a), .vy(b), .vz(d), .o(ut_d));
    type_d_cond_matrix_cases cases_u(.c, .c2, .a, .b, .d, .o(cases_d));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            tt <= '0;
            to <= '0;
            tv <= '0;
            tg <= '0;
            vg <= '0;
            gg <= '0;
            ee <= '0;
            uu <= '0;
            ut <= '0;
        end else begin
            tt <= tt_d;
            to <= to_d;
            tv <= tv_d;
            tg <= tg_d;
            vg <= vg_d;
            gg <= gg_d;
            ee <= ee_d;
            uu <= uu_d;
            ut <= ut_d;
        end
    always_ff @(posedge clk) cases <= cases_d;
endmodule
/* verilator lint_on WIDTH */
