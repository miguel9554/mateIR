/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off CASEOVERLAP */
/* verilator lint_off CMPCONST */
/* verilator lint_off UNSIGNED */
// compare_case_context.sv
// The operands of ==, !=, <, <=, >, >=, the expression and values of `inside`, and a case selector
// with all its items are ONE context (IEEE 1800-2023 §11.6.1, §11.8.1): width = the widest of
// them, signed only if all are signed. Every operand is converted to that width by the context
// sign (a signed operand is zero-extended once any operand is unsigned); a context-determined
// chain operand is evaluated at the context width, so its carry survives. An unbased unsized
// literal fills the context. An enum operand compares by value as its base integral type.

module compare_case_context (
    input  logic        clk,
    input  logic        rst_n,
    input  logic signed [3:0] sa4,
    input  logic [3:0]  ua4,
    input  logic [3:0]  a4,
    input  logic signed [7:0] sb8,
    input  logic [7:0]  a8,
    input  logic [7:0]  b8,
    input  logic [7:0]  ub8,
    input  logic [8:0]  c9,
    input  logic [15:0] a16,
    input  logic [15:0] b16,
    input  logic [1:0]  x2,
    output logic        eq_s4u8_o,
    output logic        lt_add9_o,
    output logic        gt_add_o,
    output logic        eq_and_o,
    output logic        eq_fill_o,
    output logic        ne_fill_o,
    output logic        lt_s4u8_o,
    output logic        lt_s4s8_o,
    output logic        ge_s4s8_o,
    output logic        inside_u_o,
    output logic        inside_s_o,
    output logic        enum_eq_o,
    output logic        enum_lt_o,
    output logic        enum_ge_o,
    output logic        enum_same_o,
    output logic        enum_int_gt_o,
    output logic        enum_def_gt_o,
    output logic        enum_u_lt_o,
    output logic        enum_u_eq_o,
    output logic [3:0]  case_negu_o,
    output logic [3:0]  case_16_o,
    output logic [3:0]  case_negs_o,
    output logic [3:0]  case_ff_o,
    output logic [3:0]  case_add9_o,
    output logic [3:0]  case_add32_o,
    output logic [3:0]  case_casez_o,
    output logic [3:0]  case_s_o,
    output logic [3:0]  case_fill_o,
    output logic [3:0]  case_addm1_o,
    output logic [3:0]  case_subm1_o,
    output logic [3:0]  case_sparse_o,
    output logic [3:0]  case_sparse_e_o,
    output logic [3:0]  case_usub_o,
    output logic [3:0]  case_usum_o,
    output logic signed [15:0] ext_bs4_o,
    output logic signed [15:0] ext_u2_o
);

    typedef enum logic [1:0] {E_A, E_B, E_C, E_D} e_t;
    e_t e;
    e_t f;
    assign e = e_t'(x2);
    assign f = E_C;

    // an enum compares as its base integral type: `enum int` and a plain `enum` are signed
    typedef enum int {I_NEG = -1, I_ZERO = 0, I_ONE = 1} ei_t;
    enum {D0, D1, D2, D3} ed;
    ei_t ei;
    assign ei = (x2 == 2'd0) ? I_NEG : (x2 == 2'd1) ? I_ZERO : I_ONE;
    assign ed = (x2 == 2'd0) ? D0 : (x2 == 2'd1) ? D1 : (x2 == 2'd2) ? D2 : D3;

    logic eq_s4u8_d, lt_add9_d, gt_add_d, eq_and_d, eq_fill_d, ne_fill_d, lt_s4u8_d, lt_s4s8_d,
          ge_s4s8_d, inside_u_d, inside_s_d, enum_eq_d, enum_lt_d, enum_ge_d,
          enum_same_d, enum_int_gt_d, enum_def_gt_d, enum_u_lt_d, enum_u_eq_d;
    logic [3:0] case_negu_d, case_16_d, case_negs_d, case_ff_d, case_add9_d, case_add32_d,
                case_casez_d, case_s_d, case_fill_d, case_addm1_d, case_subm1_d, case_sparse_d,
                case_sparse_e_d, case_usub_d, case_usum_d;

    // relational and equality operands share one context
    assign eq_s4u8_d = sa4 == ub8;              // sa4 is zero-extended: 4'hF != 8'hFF
    assign lt_add9_d = (a8 + b8) < c9;          // the sum is 9 bits wide: 0x100 < 0x0FF is false
    assign gt_add_d  = (a8 + b8) > 9'd255;
    assign eq_and_d  = (sa4 & ub8) == 8'h0F;    // sa4 zero-extended inside the chain
    assign eq_fill_d = a8 == '1;                // '1 fills the context
    assign ne_fill_d = a8 != '1;
    assign lt_s4u8_d = sa4 < ub8;               // unsigned context
    assign lt_s4s8_d = sa4 < sb8;               // signed context: sa4 is sign-extended
    assign ge_s4s8_d = sa4 >= sb8;

    // inside: one context for the expression and every value / bound (Verilator sign-extends
    // `sa4 inside {8'hFF}` instead, so that case is probed, not tested here)
    assign inside_u_d  = a4 inside {[2:5], 9};
    assign inside_s_d  = sa4 inside {[-2:1], 5};

    // enum vs integer
    assign enum_eq_d   = e == 2;
    assign enum_lt_d   = e < 3'd4;
    assign enum_ge_d   = e >= 1;
    assign enum_same_d = e == f;
    assign enum_int_gt_d = ei > -1;             // signed: I_NEG is not > -1
    assign enum_def_gt_d = ed > -1;             // signed int base: always true
    assign enum_u_lt_d = e < -1;                // enum logic [1:0] is unsigned: -1 is 0xFFFFFFFF
    assign enum_u_eq_d = e == -1;

    always_comb begin
        // -1 is 32 bits wide and unsigned context: 4-bit ua4 never equals it
        case_negu_d = 4'd1;
        case (ua4)
            -1: case_negu_d = 4'd2;
            default: case_negu_d = 4'd3;
        endcase
    end

    always_comb begin
        // 16 is never taken by a 4-bit selector, so it is not a duplicate of 0
        case_16_d = 4'd7;
        case (a4)
            0: case_16_d = 4'd1;
            16: case_16_d = 4'd2;
            1: case_16_d = 4'd4;
            default: case_16_d = 4'd3;
        endcase
    end

    always_comb begin
        case_negs_d = 4'd1;
        case (sa4)
            -1: case_negs_d = 4'd2;
            default: case_negs_d = 4'd3;
        endcase
    end

    always_comb begin
        // an unsigned item makes the case unsigned: sa4 -> 0x0F, never 8'hFF
        case_ff_d = 4'd1;
        case (sa4)
            8'hFF: case_ff_d = 4'd2;
            default: case_ff_d = 4'd3;
        endcase
    end

    always_comb begin
        case_add9_d = 4'd1;
        case (a8 + b8)
            9'h100: case_add9_d = 4'd2;
            default: case_add9_d = 4'd3;
        endcase
    end

    always_comb begin
        // 32-bit items: the sum is evaluated at 32 bits, so 0x100 is not 0
        case_add32_d = 4'd1;
        case (a8 + b8)
            0: case_add32_d = 4'd2;
            1: case_add32_d = 4'd4;
            default: case_add32_d = 4'd3;
        endcase
    end

    always_comb begin
        case_casez_d = 4'd1;
        casez (a4)
            4'b1??0: case_casez_d = 4'd2;
            4'b01?1: case_casez_d = 4'd4;
            default: case_casez_d = 4'd3;
        endcase
    end

    always_comb begin
        // signed selector, signed items: 8 is not a 4-bit signed value (it would be -8)
        case_s_d = 4'd1;
        case (sa4)
            0: case_s_d = 4'd2;
            1: case_s_d = 4'd4;
            8: case_s_d = 4'd5;
            -8: case_s_d = 4'd6;
            default: case_s_d = 4'd3;
        endcase
    end

    always_comb begin
        // '1 fills the 8-bit context
        case_fill_d = 4'd1;
        case (a8)
            '1: case_fill_d = 4'd2;
            default: case_fill_d = 4'd3;
        endcase
    end

    always_comb begin
        // the 32-bit unsigned item makes the sum a 32-bit value; the item is 0xFFFFFFFF
        case_addm1_d = 4'd1;
        case (a8 + b8)
            -1: case_addm1_d = 4'd2;
            default: case_addm1_d = 4'd3;
        endcase
    end

    always_comb begin
        // ua4 - 4'd1 is evaluated at 32 bits: ua4 = 0 gives 0xFFFFFFFF
        case_subm1_d = 4'd1;
        case (ua4 - 4'd1)
            -1: case_subm1_d = 4'd2;
            default: case_subm1_d = 4'd3;
        endcase
    end

    always_comb begin
        case_sparse_d = 4'd1;
        case (a16)
            0: case_sparse_d = 4'd2;
            1000: case_sparse_d = 4'd4;
            40000: case_sparse_d = 4'd5;
            default: case_sparse_d = 4'd3;
        endcase
    end

    always_comb begin
        case_sparse_e_d = 4'd1;
        case (a16 + b16)
            0: case_sparse_e_d = 4'd2;
            1000: case_sparse_e_d = 4'd4;
            40000: case_sparse_e_d = 4'd5;
            default: case_sparse_e_d = 4'd3;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            eq_s4u8_o <= 1'b0; lt_add9_o <= 1'b0; gt_add_o <= 1'b0; eq_and_o <= 1'b0;
            eq_fill_o <= 1'b0; ne_fill_o <= 1'b0; lt_s4u8_o <= 1'b0; lt_s4s8_o <= 1'b0;
            ge_s4s8_o <= 1'b0; inside_u_o <= 1'b0; inside_s_o <= 1'b0;
            enum_eq_o <= 1'b0; enum_lt_o <= 1'b0; enum_ge_o <= 1'b0; enum_same_o <= 1'b0;
            enum_int_gt_o <= 1'b0; enum_def_gt_o <= 1'b0; enum_u_lt_o <= 1'b0; enum_u_eq_o <= 1'b0;
        end else begin
            eq_s4u8_o <= eq_s4u8_d; lt_add9_o <= lt_add9_d; gt_add_o <= gt_add_d;
            eq_and_o <= eq_and_d; eq_fill_o <= eq_fill_d; ne_fill_o <= ne_fill_d;
            lt_s4u8_o <= lt_s4u8_d; lt_s4s8_o <= lt_s4s8_d; ge_s4s8_o <= ge_s4s8_d;
            inside_u_o <= inside_u_d; inside_s_o <= inside_s_d;
            enum_eq_o <= enum_eq_d; enum_lt_o <= enum_lt_d; enum_ge_o <= enum_ge_d;
            enum_same_o <= enum_same_d;
            enum_int_gt_o <= enum_int_gt_d; enum_def_gt_o <= enum_def_gt_d;
            enum_u_lt_o <= enum_u_lt_d; enum_u_eq_o <= enum_u_eq_d;
        end
    end

    // unique case: the table would be 32 bits wide (item -1 at the 32-bit context), so it is a
    // priority chain whose no-match arm is the default
    always_comb begin
        case_usub_d = 4'd1;
        unique case (ua4 - 4'd1)
            -1: case_usub_d = 4'd2;
            0: case_usub_d = 4'd4;
            default: case_usub_d = 4'd3;
        endcase
    end

    always_comb begin
        case_usum_d = 4'd1;
        unique case (a8 + b8)
            -1: case_usum_d = 4'd2;
            9'h1FF: case_usum_d = 4'd4;
            8'hFF: case_usum_d = 4'd5;
            default: case_usum_d = 4'd3;
        endcase
    end

    // an enum extends by its base type's sign: bit signed [3:0] sign-extends, logic [1:0] not
    typedef enum bit signed [3:0] {B_NEG = -3, B_ZERO = 0, B_POS = 5, B_M1 = -1} bs4_t;
    bs4_t e_bs4;
    assign e_bs4 = (x2 == 2'd0) ? B_NEG : (x2 == 2'd1) ? B_ZERO : (x2 == 2'd2) ? B_POS : B_M1;
    logic signed [15:0] ext_bs4_d, ext_u2_d;
    assign ext_bs4_d = e_bs4;
    assign ext_u2_d = e;

    always_ff @(posedge clk) begin
        case_usub_o <= case_usub_d; case_usum_o <= case_usum_d;
        ext_bs4_o <= ext_bs4_d; ext_u2_o <= ext_u2_d;
        case_negu_o <= case_negu_d; case_16_o <= case_16_d; case_negs_o <= case_negs_d;
        case_ff_o <= case_ff_d; case_add9_o <= case_add9_d; case_add32_o <= case_add32_d;
        case_casez_o <= case_casez_d; case_s_o <= case_s_d; case_fill_o <= case_fill_d;
        case_addm1_o <= case_addm1_d; case_subm1_o <= case_subm1_d;
        case_sparse_o <= case_sparse_d; case_sparse_e_o <= case_sparse_e_d;
    end

endmodule
