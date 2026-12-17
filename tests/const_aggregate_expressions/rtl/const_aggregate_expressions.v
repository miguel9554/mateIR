package const_aggregate_pkg;
    typedef struct packed { logic [3:0] N; logic [3:0] tag; } inner_t;
    typedef struct packed { inner_t a; logic valid; } outer_t;
    typedef struct packed { logic [3:0] exp_bits; logic [3:0] frac_bits; } encoding_t;
    typedef enum logic [1:0] { E0, E1, E2 } e_t;
    typedef struct packed { e_t N; logic [1:0] x; } packed_enum_t;
    typedef struct { e_t N; logic [1:0] x; } unpacked_enum_t;

    localparam outer_t D = '{'{4'd7, 4'd2}, 1'b1};
    localparam encoding_t FP_ENCODINGS[2] = '{'{4'd5, 4'd3}, '{4'd8, 4'd6}};
    localparam packed_enum_t PC = '{E2, 2'd0};
endpackage

module const_aggregate_child #(parameter logic [3:0] P = 4'd0) (
    output wire [3:0] q
);
    if (P != 4'd7) $fatal(1, "P must be 7");
    assign q = P;
endmodule

module const_aggregate_enum_child #(
    parameter const_aggregate_pkg::e_t P = const_aggregate_pkg::E0,
    parameter logic [1:0] EXPECTED = 2'd0
) (
    output wire [1:0] q
);
    if (P != EXPECTED) $fatal(1, "Enum override does not match its expected encoding");
    assign q = P;
endmodule

/* verilator lint_off WIDTHEXPAND */
module const_aggregate_expressions (
    input wire clk,
    input wire rst_n,
    output logic [103:0] y,
    output logic [3:0] y_free
);
    import const_aggregate_pkg::*;
    localparam outer_t COPY = D;
    localparam logic [3:0] N = COPY.a.N;
    localparam inner_t INNER = const_aggregate_pkg::D.a;
    localparam int FMT = 1;
    localparam encoding_t ENC = const_aggregate_pkg::FP_ENCODINGS[FMT];
    localparam logic [3:0] EXP = const_aggregate_pkg::FP_ENCODINGS[FMT].exp_bits;

    typedef int row_t[2];
    localparam row_t ROW_A = '{11, 12};
    localparam row_t ROW_B = '{21, 22};
    // Use literal reference values where Verilator cannot fold the multidimensional selects.
`ifdef VERILATOR
    localparam row_t ROW = '{21, 22};
    localparam int M = 11;
    localparam int M_NEXT = 12;
`else
    localparam row_t MATRIX[2:1] = '{ROW_A, ROW_B};
    localparam row_t ROW = MATRIX[1];
    localparam int M = MATRIX[2][0];
    localparam int M_NEXT = MATRIX[2][1];
`endif

    typedef struct { int n; logic [3:0] tag; } pair_t;
    localparam pair_t LEFT = '{19, 4'd4};
    localparam pair_t RIGHT = '{23, 4'd6};
    localparam pair_t CHOSEN = 1'b0 ? LEFT : RIGHT;
    localparam row_t ROW_PICK = 1'b1 ? ROW : ROW_A;
`ifdef VERILATOR
    // The reference simulator cannot fold whole-array equality in a localparam.
    localparam bit SAME = (CHOSEN.n == RIGHT.n) && (CHOSEN.tag == RIGHT.tag) &&
                          (ROW_PICK[0] == ROW[0]) && (ROW_PICK[1] == ROW[1]);
    localparam bit DIFFERENT = ((CHOSEN.n != LEFT.n) || (CHOSEN.tag != LEFT.tag)) &&
                               ((ROW_PICK[0] != ROW_A[0]) || (ROW_PICK[1] != ROW_A[1]));
`else
    localparam bit SAME = (CHOSEN == RIGHT) && (ROW_PICK == ROW);
    localparam bit DIFFERENT = (CHOSEN != LEFT) && (ROW_PICK != ROW_A);
`endif

    localparam inner_t CAST = inner_t'(12'h1BA);
    localparam int SIGNED = $signed(4'hE);
    localparam int UNSIGNED = $unsigned(-4'sd2);
    localparam int WIDTHS[5] = {$bits(inner_t), $bits(outer_t), $bits(encoding_t), 3, 4};
`ifdef VERILATOR
    localparam int SPLICE[3:0] = '{17, ROW[0], ROW[1], 29};
`else
    localparam int SPLICE[3:0] = {17, ROW, 29};
`endif

    if (N != 4'd7) $fatal(1, "N must be 7");
    if (COPY.a.N != 4'd7 || COPY.a.tag != 4'd2 || COPY.valid != 1'b1)
        $fatal(1, "COPY must be {7,2,1}");
    if (INNER != 8'h72) $fatal(1, "INNER must be 8'h72");
    if (ENC != 8'h86 || EXP != 4'd8) $fatal(1, "ENC must be {8,6}");
    if (M != 11 || M_NEXT != 12 || ROW[0] != 21 || ROW[1] != 22)
        $fatal(1, "MATRIX and ROW must preserve declaration order");
    if (CHOSEN.n != 23 || CHOSEN.tag != 4'd6) $fatal(1, "CHOSEN must be {23,6}");
    if (ROW_PICK[0] != 21 || ROW_PICK[1] != 22) $fatal(1, "ROW_PICK must be {21,22}");
    if (SAME != 1'b1 || DIFFERENT != 1'b1) $fatal(1, "aggregate equality failed");
`ifndef VERILATOR
    if ((CHOSEN == LEFT) || (ROW_PICK == ROW_A) || (CHOSEN != RIGHT) || (ROW_PICK != ROW))
        $fatal(1, "aggregate equality false cases failed");
`endif
    if (CAST != 8'hBA) $fatal(1, "CAST must be 8'hBA");
    if (SIGNED != -2 || UNSIGNED != 14) $fatal(1, "signedness conversion failed");
    if (WIDTHS[0] != 8 || WIDTHS[1] != 9 || WIDTHS[2] != 8 ||
        WIDTHS[3] != 3 || WIDTHS[4] != 4) $fatal(1, "WIDTHS must be {8,9,8,3,4}");
    if (SPLICE[3] != 17 || SPLICE[2] != 21 || SPLICE[1] != 22 || SPLICE[0] != 29)
        $fatal(1, "SPLICE must be {17,21,22,29}");

    wire [3:0] q;
    const_aggregate_child #(.P(INNER.N)) u_child (.q(q));

    localparam packed_enum_t PACKED_ENUM = '{E2, 2'd1};
    localparam unpacked_enum_t UNPACKED_ENUM = '{E1, 2'd2};
    localparam e_t ENUMS[2] = '{E2, E1};
    wire [1:0] q_packed, q_unpacked, q_package, q_array;
    const_aggregate_enum_child #(.P(PACKED_ENUM.N), .EXPECTED(2'd2))
        u_packed (.q(q_packed));
    const_aggregate_enum_child #(.P(UNPACKED_ENUM.N), .EXPECTED(2'd1))
        u_unpacked (.q(q_unpacked));
    const_aggregate_enum_child #(.P(const_aggregate_pkg::PC.N), .EXPECTED(2'd2))
        u_package (.q(q_package));
    const_aggregate_enum_child #(.P(ENUMS[1]), .EXPECTED(2'd1))
        u_array (.q(q_array));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= {q_packed, q_unpacked, q_package, q_array,
                   2'd0, COPY, N, INNER, ENC, EXP, 5'(M), 4'(M_NEXT), 5'(ROW[0]),
                   5'(ROW_PICK[1]), 5'(CHOSEN.n), CHOSEN.tag, SAME, DIFFERENT,
                   CAST, 5'(SIGNED), 5'(UNSIGNED), 4'(WIDTHS[1]), 5'(SPLICE[1]), q};
    end
    always_ff @(posedge clk) y_free <= N;
endmodule
