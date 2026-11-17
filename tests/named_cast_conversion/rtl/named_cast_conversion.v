/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// A cast to an enum or packed struct type converts like an assignment (IEEE 1800-2023 6.24.1):
// truncation, zero-extension of an unsigned operand, sign-extension of a signed one.
module named_cast_conversion (
    input  wire              clk,
    input  wire              rst_n,
    input  wire        [7:0] u8,
    input  wire signed [7:0] s8,
    input  wire        [1:0] u2,
    input  wire signed [1:0] s2,
    input  wire       [15:0] u16,
    output reg         [3:0] en_trunc,
    output reg         [7:0] en_zext,
    output reg         [7:0] en_sext,
    output reg         [3:0] en_wide_u,
    output reg         [3:0] en_arith,
    output reg         [7:0] st_same,
    output reg         [7:0] st_trunc,
    output reg         [7:0] st_zext,
    output reg         [7:0] st_sext,
    output reg         [7:0] st_arith,
    output reg         [7:0] en_cs,
    output reg         [7:0] en_cz,
    output reg         [7:0] en_ssum
);
    typedef enum logic [3:0] { E0 = 4'd0, E1 = 4'd1, E5 = 4'd5, EF = 4'd15 } e4_t;
    typedef enum logic [7:0] { B0 = 8'd0, B1 = 8'd1 } e8_t;
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } p8_t;

    e4_t e_trunc, e_arith, e_wide_u;
    e8_t e_zext, e_sext, e_cs, e_cz, e_ssum;
    p8_t p_same, p_trunc, p_zext, p_sext, p_arith;

    always_comb begin
        e_trunc  = e4_t'(u8);        // 8 -> 4 bits, truncates
        e_zext   = e8_t'(u2);        // 2 -> 8 bits, unsigned operand zero-extends
        e_sext   = e8_t'(s2);        // 2 -> 8 bits, signed operand sign-extends
        e_wide_u = e4_t'(u16);       // 16 -> 4 bits
        e_arith  = e4_t'(u8 + 8'd3); // expression operand
        e_cs     = e8_t'(2'sb11);     // signed constant sign-extends
        e_cz     = e8_t'(2'b11);      // unsigned constant zero-extends
        e_ssum   = e8_t'(s2 + s2);    // signed 2-bit expression sign-extends
        p_same   = p8_t'(u8);
        p_trunc  = p8_t'(u16);
        p_zext   = p8_t'(u2);
        p_sext   = p8_t'(s2);
        p_arith  = p8_t'(s8 + 8'sd1);
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            en_trunc <= 4'h0; en_zext <= 8'h0; en_sext <= 8'h0;
            en_wide_u <= 4'h0; en_arith <= 4'h0; en_cs <= 8'h0;
        end else begin
            en_trunc <= e_trunc; en_zext <= e_zext; en_sext <= e_sext;
            en_wide_u <= e_wide_u; en_arith <= e_arith; en_cs <= e_cs;
        end
    end
    always @(posedge clk) begin
        st_same <= p_same; st_trunc <= p_trunc; st_zext <= p_zext; st_sext <= p_sext;
        st_arith <= p_arith; en_cz <= e_cz; en_ssum <= e_ssum;
    end
endmodule
