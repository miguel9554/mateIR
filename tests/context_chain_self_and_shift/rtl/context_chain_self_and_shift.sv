/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// context_chain_self_and_shift.sv
// A context-determined chain with no assignment context (concat operand, if condition, index
// expression) is sized as ONE expression at its own width (IEEE 1800-2023 §11.6.1): the widest
// leaf, signed only if every leaf is. Shifts join the chain: the left operand is evaluated at the
// chain width and extended by the chain sign, the count is self-determined and `>>>` is
// arithmetic only in a signed chain. A right shift needs the operand bits above it, so the chain
// is evaluated at max(context, widest leaf) and then truncated.

module context_chain_self_and_shift (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [7:0] a8,
    input  logic [7:0] b8,
    input  logic [8:0] c9,
    input  logic signed [3:0] sa4,
    input  logic signed [3:0] sb4,
    input  logic signed [7:0] sa8,
    input  logic [2:0] s3,
    input  logic [3:0] i4,
    input  logic [3:0] j4,
    input  logic [31:0] v,
    output logic [8:0] cat9_o,
    output logic [7:0] cat8_o,
    output logic [8:0] shl9_o,
    output logic [8:0] shladd9_o,
    output logic [7:0] sshl8_o,
    output logic [7:0] lsr8_o,
    output logic [7:0] asr8_o,
    output logic [8:0] asr9_o,
    output logic [7:0] uasr8_o,
    output logic [3:0] shr4_o,
    output logic [3:0] shr4add_o,
    output logic [8:0] shlv9_o,
    output logic [8:0] shrv9_o,
    output logic idx_o,
    output logic        cmp_o,
    output logic        cmp9_o,
    output logic [7:0]  w1_o,
    output logic [39:0] w2_o,
    output logic [39:0] y40_o
);

    logic [8:0] cat9_o_d;
    logic [7:0] cat8_o_d;
    logic [8:0] shl9_o_d;
    logic [8:0] shladd9_o_d;
    logic [7:0] sshl8_o_d;
    logic [7:0] lsr8_o_d;
    logic [7:0] asr8_o_d;
    logic [8:0] asr9_o_d;
    logic [7:0] uasr8_o_d;
    logic [3:0] shr4_o_d;
    logic [3:0] shr4add_o_d;
    logic [8:0] shlv9_o_d;
    logic [8:0] shrv9_o_d;
    logic idx_o_d;
    logic [7:0] w1_o_d;
    logic [39:0] w2_o_d;
    logic [39:0] y40_o_d;
    logic cmp_d;
    logic cmp9_d;

    assign cat9_o_d = {(a8 + b8) + c9};
    assign cat8_o_d = {(sa4 + sb4) + b8};
    assign shl9_o_d = a8 << 1;
    assign shladd9_o_d = (a8 << 1) + b8;
    assign sshl8_o_d = sa4 <<< 1;
    assign lsr8_o_d = a8 >>> 1;
    assign asr8_o_d = sa8 >>> 1;
    assign asr9_o_d = sa8 >>> 1;
    assign uasr8_o_d = (sa8 + a8) >>> 1;
    assign shr4_o_d = a8 >> 2;
    assign shr4add_o_d = (a8 + b8) >> 1;
    assign shlv9_o_d = a8 << s3;
    assign shrv9_o_d = {1'b0, a8} >> s3;
    // unbased-unsized fill literals are 1 bit self-determined (§5.7.1) and fill the chain width
    assign w1_o_d = ((a8 + b8) & '1) >> 1;
    assign w2_o_d = {(~a8 | '0), b8};
    assign y40_o_d = a8 + '1;
    assign idx_o_d = v[(i4 + j4)];

    // if conditions: the operand is a chain at its own width
    always_comb begin
        if ((a8 + b8 + c9) > 9'd255) cmp_d = 1'b1;
        else cmp_d = 1'b0;
        if ((sa4 + sb4 + b8) == 8'd0) cmp9_d = 1'b1;
        else cmp9_d = 1'b0;
    end

    // outputs with an async reset
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            cat9_o <= '0;
            cat8_o <= '0;
            shl9_o <= '0;
            shladd9_o <= '0;
            sshl8_o <= '0;
            lsr8_o <= '0;
            asr8_o <= '0;
        end else begin
            cat9_o <= cat9_o_d;
            cat8_o <= cat8_o_d;
            shl9_o <= shl9_o_d;
            shladd9_o <= shladd9_o_d;
            sshl8_o <= sshl8_o_d;
            lsr8_o <= lsr8_o_d;
            asr8_o <= asr8_o_d;
        end
    end

    // outputs without a reset
    always_ff @(posedge clk) begin
        asr9_o <= asr9_o_d;
        uasr8_o <= uasr8_o_d;
        shr4_o <= shr4_o_d;
        shr4add_o <= shr4add_o_d;
        shlv9_o <= shlv9_o_d;
        shrv9_o <= shrv9_o_d;
        idx_o <= idx_o_d;
        cmp_o <= cmp_d;
        cmp9_o <= cmp9_d;
        w1_o <= w1_o_d;
        w2_o <= w2_o_d;
        y40_o <= y40_o_d;
    end

endmodule
