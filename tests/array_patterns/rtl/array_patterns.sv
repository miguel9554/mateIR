package array_pattern_types;
    typedef logic [7:0] row_t [0:1];
    typedef struct packed { logic [3:0] hi, lo; } item_t;
    typedef item_t items_t [3:2];
endpackage

module array_pattern_port(
    input array_pattern_types::row_t a,
    input array_pattern_types::items_t b,
    output logic [31:0] y
);
    assign y = {a[0], a[1], b[3], b[2]};
endmodule

module array_patterns(
    input logic clk, rst_n, c,
    input logic [7:0] a, b,
    output logic [119:0] y, z,
    output logic [157:0] extra
);
    import array_pattern_types::*;
    typedef logic signed [8:0] wide_t;
    typedef wide_t wide_row_t [5:4];
    typedef logic [1:0][7:0] packed_t;
    typedef row_t matrix_t [2:0];
    typedef logic [7:0] one_t [0:0];
    typedef struct { row_t f; logic flag; } pair_t;
    typedef pair_t pairs_t [0:1];
    typedef logic signed [1:0][7:0] signed_packed_t;
    typedef logic [7:0] reversed_t [1:0];
    typedef struct packed {logic [2:0] h; logic [4:0] l;} other_item_t;
    typedef union packed {logic [7:0] raw; item_t view;} union_t;
    typedef union_t unions_t [0:1];
    typedef logic [1:0][3:0] nibbles_t;
    typedef nibbles_t nibble_rows_t [0:1];
    typedef item_t reverse_items_t [1:0];
    typedef reverse_items_t reverse_matrix_t [4:3];
    typedef row_t matrix2_t [0:1];
    typedef enum logic [1:0] {E0, E1, E2, E3} digit_t;
    typedef digit_t [1:0] two_digits_t;
    typedef two_digits_t digit_rows_t [0:1];
    typedef logic [3:0] nibble_pair_t [0:1];
    localparam nibble_pair_t ENUM_BITS = digit_rows_t'{4'h9, 4'h6};
    nibble_pair_t from_enum;
    digit_rows_t to_enum;
    assign from_enum = digit_rows_t'{a[3:0], b[3:0]};
`ifdef VERILATOR
    localparam digit_rows_t BITS_ENUM = '{two_digits_t'(4'h6), two_digits_t'(4'h9)};
    assign to_enum[0] = two_digits_t'(b[3:0]);
    assign to_enum[1] = two_digits_t'(a[3:0]);
`else
    localparam digit_rows_t BITS_ENUM = nibble_pair_t'{4'h6, 4'h9};
    assign to_enum = nibble_pair_t'{b[3:0], a[3:0]};
`endif

    localparam row_t K = row_t'{1: 8'h76, default: 8'h54};
    localparam row_t L = 1'b0 ? K : '{8'hab, 8'hcd};
    localparam packed_t P = packed_t'{8'hff, 8'hbc};
    localparam int BITS = $bits(row_t'{8'h12, 8'h34});
    localparam bit EQ = L == row_t'{8'hab, 8'hcd};
    localparam signed_packed_t SIGNED_P = packed_t'{8'h92, 8'h34};
    localparam packed_t UNSIGNED_P = signed_packed_t'{8'h92, 8'h34};
    localparam item_t STRUCT_P = other_item_t'{h: 3'd1, l: 5'd2};

    row_t first, second, selected;
    matrix_t matrix;
    wide_row_t wide;
    one_t single;
    items_t p, q;
    pair_t member;
    pairs_t pairs;
    packed_t pk;
    logic [31:0] port_out;

    assign first = (row_t'{a, b});
    assign second = row_t'{b, a};
    assign matrix = '{c ? first : second, first, row_t'{default: 8'hde}};
    /* verilator lint_off WIDTHEXPAND */
    assign wide = '{5: a + b, default: 8'shfe};
    /* verilator lint_on WIDTHEXPAND */
    assign single = one_t'{a};
    assign p = (items_t'{item_t'{a[7:4], a[3:0]}, item_t'{b[7:4], b[3:0]}});
    assign q = items_t'{default: 8'h42};
    assign pk = packed_t'{a, b};
    array_pattern_port u(.a(row_t'{b, a}), .b(c ? p : q), .y(port_out));

    always_comb begin
        selected = c ? (c ? first : '{b, b}) : row_t'{a, a};
        member.f = '{b, a};
        member.flag = c;
        pairs[0] = '{first, c};
        pairs[1] = '{second, !c};
    end

    wire eq = first == row_t'{a, b};
    wire ne = first != second;
    wire [119:0] result = {
        BITS[7:0], 8'($high(row_t'{a, b})), EQ, eq, ne, member.flag, pairs[1].flag, 1'b0,
        L[0], P[0], port_out, wide[5], wide[4], matrix[2][0], selected[1],
        single[0], (member.f[0] ^ pairs[0].f[1] ^ pk[1])
    };

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) z <= result;

    logic [7:0] rows [0:3];
    item_t packed_rows [0:3];
    pair_t unpacked_rows [0:3];
    row_t from_slices, from_prefix, slice_target [0:1];
    item_t from_packed [0:1];
    pairs_t from_unpacked;
    pair_t member_q;
    row_t item_q [0:1];
    signed_packed_t signed_hw;
    row_t from_struct, from_union;
    item_t from_packed_prefix [0:1];
    assign from_union = unions_t'{a, b};
    assign from_packed_prefix = nibble_rows_t'{a, b};
    localparam row_t UNION_P = unions_t'{8'h56, 8'h78};
`ifdef VERILATOR
    // IEEE 1800 7.6 copies elements in declaration order across different bounds.
    assign from_struct = '{a, b};
    localparam items_t VECTOR_P = '{8'h9a, 8'hbc};
    localparam items_t PACKED_P = '{8'hde, 8'hf0};
    localparam matrix2_t MATRIX_P = '{'{8'h12, 8'h34}, '{8'h56, 8'h78}};
`else
    assign from_struct = reverse_items_t'{a, b};
    localparam items_t VECTOR_P = row_t'{8'h9a, 8'hbc};
    localparam items_t PACKED_P = nibble_rows_t'{8'hde, 8'hf0};
    localparam matrix2_t MATRIX_P = reverse_matrix_t'{
        3: reverse_items_t'{0: 8'h78, 1: 8'h56},
        4: reverse_items_t'{0: 8'h34, 1: 8'h12}
    };
`endif
    assign rows = '{a, b, b, a};
    assign packed_rows = '{a, b, b, a};
    assign unpacked_rows = '{'{first, c}, '{second, !c}, '{second, c}, '{first, !c}};
    assign from_slices = c ? rows[0:1] : rows[2:3];
    assign from_packed = c ? packed_rows[0:1] : packed_rows[2:3];
    assign signed_hw = packed_t'{a, b};
`ifdef VERILATOR
    // IEEE 1800 7.6 pairs elements in declaration order across different bounds.
    localparam row_t PREFIX_P = '{8'h12, 8'h34};
    assign from_prefix = '{a, b};
`else
    localparam row_t PREFIX_P = reversed_t'{8'h12, 8'h34};
    assign from_prefix = reversed_t'{0: b, 1: a};
`endif
    always_comb begin
        slice_target[0] = first;
        slice_target[1:1] = c ? matrix[2:2] : matrix[1:1];
    end
    wire matrix_eq = matrix == matrix_t'{from_slices, first, row_t'{default: 8'hde}};
    wire matrix_ne = matrix != matrix_t'{from_slices, first, row_t'{default: 8'hde}};
    wire struct_eq = p == q;
    wire struct_ne = p != q;
    always_ff @(posedge clk) begin
        from_unpacked <= c ? unpacked_rows[2:3] : pairs;
        member_q.f <= '{a, b};
        member_q.flag <= c;
        item_q[0] <= '{b, a};
        item_q[1] <= '{a, b};
        extra <= {SIGNED_P[1], UNSIGNED_P[0], STRUCT_P, signed_hw[1],
                  PREFIX_P[0], from_prefix[0], from_packed[0], from_unpacked[0].f[0],
                  member_q.f[0], item_q[0][0], matrix_eq, matrix_ne, struct_eq, struct_ne,
                  slice_target[1][0] == a, from_slices[0] == b,
                  from_struct[0], from_union[1], from_packed_prefix[0],
                  UNION_P[0], VECTOR_P[3], PACKED_P[2], MATRIX_P[0][1],
                  from_enum[0], to_enum[0], ENUM_BITS[0], BITS_ENUM[0]};
    end
endmodule
