package type_d_const_shared_pkg;
    typedef enum logic [3:0] {A = 1, B = 9, C = 12} en_t;
    typedef logic [3:0] nibble_t;
endpackage

// A constant held by a procedural variable is read by an expression and then cast or assigned to
// another width. That must not change the value or the width that the earlier reader sees.
module type_d_const_shared import type_d_const_shared_pkg::*; (
    input  logic         clk, rst_n,
    input  logic [23:0]  x,
    output logic [195:0] y, z
);
    wire       c = x[0];
    wire [7:0] a = x[15:8], b = x[23:16];

    en_t         e, f, g;
    logic        equal, compared;
    logic [1:0]  e_low, f_low, g_low;
    logic [3:0]  chosen_enum, mux_low, and_low, same_low, compare_low;
    logic [7:0]  mux_narrow, mux_wide, masked, sum, same_sign;
    logic [15:0] mux_ext, sum_ext;
    logic signed [7:0] v;
    logic [7:0]  u;
    logic [11:0] joined, joined_wide, joined_type, joined_sign, joined_unsigned;
    logic [1:0]  low;
    logic [7:0]  wide, from_unsigned;
    nibble_t     narrowed;
    logic signed [15:0] from_signed;
    en_t         h;
    logic signed [3:0] w;

    always_comb begin
        e = A;
        f = B;
        equal = e == f;
        e_low = 2'(e);
        f_low = 2'(f);

        g = C;
        chosen_enum = c ? g : a[3:0];
        g_low = 2'(g);

        v = 8'sh9a;
        mux_narrow = c ? v : a;
        mux_low = 4'(v);

        v = 8'sh9b;
        mux_wide = c ? v : a;
        mux_ext = 16'(v);

        v = 8'sh9c;
        masked = v & a;
        and_low = 4'(v);

        v = 8'sh9d;
        sum = v + a;
        sum_ext = 16'(v);

        v = 8'sh9e;
        compared = (c ? v : a) == b;
        compare_low = 4'(v);

        u = 8'h9f;
        same_sign = c ? u : a;
        same_low = 4'(u);

        h = B;
        joined = {h, a};
        low = h;

        h = C;
        joined_wide = {h, a};
        wide = h;

        u = 8'ha5;
        joined_type = {u, a[3:0]};
        narrowed = nibble_t'(u);

        u = 8'hb6;
        joined_sign = {u, a[3:0]};
        from_signed = signed'(u);

        w = 4'shd;
        joined_unsigned = {w, a};
        from_unsigned = $unsigned(w);
    end

    wire [195:0] result = {joined, joined_wide, joined_type, joined_sign, joined_unsigned, low, wide, narrowed,
                           from_signed, from_unsigned[5:0],
                           equal, compared, e_low, f_low, g_low, chosen_enum, mux_low, and_low, same_low,
                           compare_low, mux_narrow, mux_wide, masked, sum, same_sign, mux_ext, sum_ext};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) y <= 0;
        else y <= result;
    always_ff @(posedge clk) z <= result;
endmodule
