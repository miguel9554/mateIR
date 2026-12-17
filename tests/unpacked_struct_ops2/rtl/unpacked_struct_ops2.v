// Unpacked structs: == / != (variables, localparams, package constants), nested default:
// as a reset value and a flop initial value (members of different widths), package constants,
// a struct parameter and localparams, same-type and bit-stream casts.
// A struct parameter with a default value.
`ifdef VERILATOR
// '{default: '1} on nested structs is not all-ones here; the explicit all-ones value.
`define ALL_ONES_BIG '{p: '{x: 8'hFF, y: 4'hF}, w: 16'hFFFF, z: 1'b1}
`else
`define ALL_ONES_BIG '{default: '1}
`endif

module unpacked_struct_ops2_sub import unpacked_struct_ops2_pkg::*; #(
    parameter pt_t P = '{x: 8'h12, y: 4'h3}
) (
    input  logic [7:0]  a,
    input  logic [3:0]  b,
    output logic [11:0] v
);
    pt_t pw;
    assign pw = P;
    assign v = {pw.x ^ a, pw.y ^ b};
endmodule

module unpacked_struct_ops2 import unpacked_struct_ops2_pkg::*; (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [1:0]  sel,
    input  logic        en,
    input  logic [7:0]  a,
    input  logic [3:0]  b,
    output logic [3:0]  o_cmp,
    output logic [3:0]  o_lp,
    output logic [15:0] o_lpw,
    output logic [28:0] o_rst1,
    output logic [28:0] o_rst0,
    output logic [28:0] o_init,
    output logic [11:0] o_pkg,
    output logic [28:0] o_pkgb,
    output logic [11:0] o_param,
    output logic [11:0] o_cast_v,
    output logic [11:0] o_cast_s,
    output logic [4:0]  o_tern,
    output logic [3:0]  o_tern_q,
    output logic [4:0]  o_tern_lp,
    output logic [11:0] o_cast_pk,
    output logic [11:0] o_cast_rev,
    output logic [11:0] o_cast_tern,
    output logic [11:0] o_to_vec,
    output logic [15:0] o_to_signed,
    output logic [11:0] o_to_pk,
    output logic [23:0] o_default
);
    // Struct localparams, compared in a constant expression.
    localparam pt_t   L   = '{x: 8'h5A, y: 4'h9};
    localparam pt_t   M   = '{x: 8'h5A, y: 4'h9};
`ifdef VERILATOR
    // Constant == / != between unpacked structs: evaluated here by hand (L == M, L != PKG_C).
    localparam logic  LP_EQ = 1'b1;
    localparam logic  LP_NE = 1'b1;
`else
    localparam logic  LP_EQ = (L == M);
    localparam logic  LP_NE = (L != PKG_C);
`endif
    localparam big_t  LB0 = '{default: '0};
    localparam big_t  LB1 = `ALL_ONES_BIG;
    assign o_lp  = {LP_EQ, LP_NE, LB1.z, LB0.z};
    assign o_lpw = (LB1.w & {a, a}) | LB0.w;

    // == and != between struct values.
    pt_t i0, i1;
    always_comb begin
        i0.x = a;
        i0.y = b;
        i1.x = en ? a : ~a;
        i1.y = b;
    end
    assign o_cmp = {i0 == i1, i0 != i1, i0 == PKG_C, i0 == L};

    // Nested default: as an async reset value ('1 and '0) over members of widths 8, 4, 16, 1.
    big_t n1, n0;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) n1 <= `ALL_ONES_BIG;
        else begin
            n1.p.x <= a;
            n1.p.y <= b;
            n1.w   <= {b, a, b};
            n1.z   <= en;
        end
    end
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) n0 <= '{default: '0};
        else        n0 <= '{p: '{x: a, y: b}, w: {a, a}, z: ~en};
    end
    assign o_rst1 = {n1.p.x, n1.p.y, n1.w, n1.z};
    assign o_rst0 = {n0.p.x, n0.p.y, n0.w, n0.z};

    // Nested default: as a flop initial value.
    big_t ni = `ALL_ONES_BIG;
    always_ff @(posedge clk) begin
        if (en) ni <= '{p: '{x: {4'h0, b}, y: a[3:0]}, w: {b, b, b, b}, z: a[0]};
    end
    assign o_init = {ni.p.x, ni.p.y, ni.w, ni.z};

    // Whole package constants: assigned to a variable, used as a reset value, and nested default.
    pt_t cpk, qpk;
    big_t bpk;
    assign cpk = PKG_C;
    assign bpk = PKG_B;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) qpk <= PKG_C;
        else        qpk <= i0;
    end
    assign o_pkg  = {cpk.x ^ qpk.x, cpk.y ^ qpk.y};
    assign o_pkgb = {bpk.p.x, bpk.p.y, bpk.w, bpk.z};

    // Struct parameter (Verilator cannot override a struct parameter, so only its default).
    unpacked_struct_ops2_sub u_def (.a(a), .b(b), .v(o_param));

    // Casts: a bit-stream cast from a 12-bit vector, and the identity cast of the same type.
    pt_t cv, cs;
`ifdef VERILATOR
    // The member-wise equivalent (this simulator has no cast to an unpacked struct).
    always_comb begin
        cv.x = a;
        cv.y = b;
        cs = i1;
    end
`else
    assign cv = pt_t'({a, b});
    assign cs = pt_t'(i1);
`endif
    assign o_cast_v = {cv.x, cv.y};
    assign o_cast_s = {cs.x, cs.y};

    // ?: of unpacked structs as an operand of == / !=, on either side, nested, with member,
    // array element, function call and package constant arms.
    function automatic pt_t flip(input pt_t v);
        flip.x = v.x ^ 8'h01;
        flip.y = v.y;
    endfunction
    pt_t ar [0:1];
    always_comb begin
        ar[0] = i1;
        ar[1] = i0;
    end
    assign o_tern = {(en ? i0 : i1) == i1,
                     i0 != (sel[0] ? n0.p : ar[1]),
                     (sel[1] ? (en ? i0 : ar[0]) : i1) == (sel[0] ? i0 : i1),
                     (sel[0] ? flip(i0) : i0) == i0,
                     (sel[1] ? PKG_C : cpk) == PKG_C};
    always_ff @(posedge clk) begin
        if ((sel[0] ? i0 : i1) == i0) o_tern_q <= b;
        else                          o_tern_q <= ~b;
    end

    // The same in constant expressions; a cast of a constant compared with a constant.
    localparam pk_t  K    = '{f: 5'h0B, g: 7'h29};
    localparam rev_t R    = '{hi: 4'sh5, lo: 8'hA9};
`ifdef VERILATOR
    localparam logic T_EQ = 1'b1;
    localparam logic T_NE = 1'b1;
    localparam logic T_CV = 1'b1;
    localparam logic T_CR = 1'b1;
    localparam logic T_BV = 1'b1;
`else
    localparam logic T_EQ = ((K.f == 5'h0B) ? L : PKG_C) == M;
    localparam logic T_NE = L != ((K.f == 5'h0B) ? PKG_C : L);
    localparam logic T_CV = pt_t'(K) == L;
    localparam logic T_CR = pt_t'(R) == ((K.f == 5'h0B) ? pt_t'(12'h5A9) : PKG_C);
    localparam logic T_BV = u12_t'(L) == 12'h5A9;
`endif
    assign o_tern_lp = {T_EQ, T_NE, T_CV, T_CR, T_BV};

    // Bit-stream casts to and from an unpacked struct of the same bit count (first member = MSBs).
    pk_t  pk0, pk1;
    rev_t rv;
    assign pk0   = {b, a};
    assign pk1   = {a, b};
    assign rv.hi = b;
    assign rv.lo = a;
    pt_t  c_pk, c_rev, c_tern;
    pk_t  t_pk;
`ifdef VERILATOR
    always_comb begin
        {c_pk.x, c_pk.y}     = pk0;
        {c_rev.x, c_rev.y}   = {b, a};
        {c_tern.x, c_tern.y} = en ? pk0 : {b, b, b};
        t_pk                 = en ? {i0.x, i0.y} : {i1.x, i1.y};
    end
    assign o_to_vec    = {i1.x, i1.y};
    assign o_to_signed = {{4{i0.x[7]}}, i0.x, i0.y};
`else
    assign c_pk        = pt_t'(pk0);
    assign c_rev       = pt_t'(rv);
    assign c_tern      = pt_t'(en ? pk0 : {b, b, b});
    assign t_pk        = pk_t'(en ? i0 : i1);
    assign o_to_vec    = u12_t'(i1);
    assign o_to_signed = s12_t'(i0);
`endif
    assign o_cast_pk   = {c_pk.x, c_pk.y};
    assign o_cast_rev  = {c_rev.x, c_rev.y};
    assign o_cast_tern = {c_tern.x, c_tern.y};
    assign o_to_pk     = {t_pk.f ^ pk1.f, t_pk.g};

    // default: whose value has the element's struct type is the whole element.
    pt_t dflt [0:1];
    assign dflt      = '{default: i1};
    assign o_default = {dflt[0].x, dflt[0].y, dflt[1].x, dflt[1].y};
endmodule
