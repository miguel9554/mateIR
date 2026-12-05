/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// assign_context_width.sv
// A context-determined expression (IEEE 1800-2023 §11.6.1, §11.8.2) is evaluated at the width
// of its assignment-like context: its leaves are extended to that width by the sign of the
// WHOLE expression (signed only if every leaf is signed) BEFORE the operation runs. Covers
// assignment (whole, partial, struct field), conditional arms, size cast, function return,
// input actual, and compound assignment.

module assign_context_width (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [7:0]  ua8,
    input  logic [7:0]  ub8,
    input  logic signed [7:0] sa8,
    input  logic signed [7:0] sb8,
    input  logic        c,

    output logic [8:0]  add9_o,
    output logic [8:0]  not9_o,
    output logic [8:0]  mux9_o,
    output logic [8:0]  castnot9_o,
    output logic [8:0]  neg9_o,
    output logic [8:0]  andor9_o,
    output logic [8:0]  retnot9_o,
    output logic [8:0]  actual9_o,
    output logic [8:0]  sand9_o,
    output logic [8:0]  uxor9_o,
    output logic [8:0]  mixed9_o,
    output logic [3:0]  low4_o,
    output logic [8:0]  sadd9_o,
    output logic [15:0] part_o,
    output logic [15:0] struct_o,
    output logic [8:0]  castadd9_o,
    output logic [8:0]  acc9_o,
    output logic [7:0]  cnt_o,
    output logic [15:0] yadd16_o,
    output logic [15:0] zand16_o,
    output logic [8:0]  cat_o,
    output logic [8:0]  pst_o,
    output logic signed [15:0] ys_o,
    output logic [7:0]  shl_o,
    output logic signed [7:0] asr_o,
    output logic        lt_cat_o,
    output logic        lt_u2s_o,
    output logic        lt_mux_o
);

    typedef struct packed {
        logic [6:0] pad;
        logic [8:0] f9;
    } s_t;

    typedef struct packed {
        logic [3:0] hi;
        logic [4:0] lo;
    } p9_t;

    function automatic logic [8:0] not_ret(input logic [7:0] x);
        return ~x;
    endfunction

    function automatic logic [8:0] zext_ret(input logic [7:0] x);
        return x;
    endfunction

    logic [8:0]  add9;
    logic [8:0]  not9;
    logic [8:0]  mux9;
    logic [8:0]  castnot9;
    logic [8:0]  neg9;
    logic [8:0]  andor9;
    logic [8:0]  retnot9;
    logic [8:0]  actual9;
    logic [8:0]  sand9;
    logic [8:0]  uxor9;
    logic [8:0]  mixed9;
    logic [3:0]  low4;
    logic [8:0]  sadd9;
    logic [15:0] part;
    s_t          st;
    logic [8:0]  castadd9;
    logic [8:0]  acc9;
    logic [15:0] y16;
    logic [15:0] z16;
    logic        co;
    logic [7:0]  cs;
    p9_t         p9;
    logic signed [15:0] ys;
    logic [7:0]  cnt;
    logic [7:0]  cnt_n;
    logic [7:0]  shl;
    logic signed [7:0] asr;
    logic signed [3:0] t_cat;
    logic signed [3:0] t_u2s;
    logic signed [3:0] t_mux;
    logic        lt_cat;
    logic        lt_u2s;
    logic        lt_mux;

    always_comb begin
        add9     = ua8 + ub8;
        not9     = ~ua8;
        mux9     = c ? ua8 + ub8 : ua8;
        castnot9 = 9'(~ua8);
        neg9     = -ua8;
        andor9   = (ua8 & ub8) | ~ub8;
        retnot9  = not_ret(ua8);
        // the actual is evaluated at the 8-bit formal's width: the carry is dropped
        actual9  = zext_ret(ua8 + 8'd1);
        sand9    = sa8 & sb8;
        uxor9    = ua8 ^ sb8;
        mixed9   = $signed(ua8) + ub8;
        low4     = sa8 + 1;
        sadd9    = sa8 + sb8;
        part[8:0]  = ua8 + ub8;
        part[15:9] = 7'd0;
        st.f9    = ua8 + ub8;
        st.pad   = 7'd0;
        castadd9 = 9'(ua8 + ub8);
        acc9     = ua8;
        acc9    += ub8;
        // compound: the chain is evaluated at the target width, the carry is kept
        y16      = ua8;
        y16     += ua8 + ub8;
        z16      = {ub8, ua8};
        z16     &= ~ua8;
        // LHS concatenation is an unsigned vector of the summed widths
        {co, cs} = ua8 + ub8;
        // packed struct target
        p9       = ua8 + ub8;
        // x is signed, so the chain is signed
        ys       = sa8;
        ys      += sa8 + sb8;
        cnt_n    = cnt;
        cnt_n   += 1;
        // compound shift: the result takes the left operand's type
        shl      = ua8;
        shl    <<= 1;
        asr      = sa8;
        asr   >>>= 1;
        // a signed target keeps its sign when read back, however the source was typed
        t_cat    = {ua8[3:0]};
        lt_cat   = t_cat < 4'sd0;
        t_u2s    = ua8[3:0];
        lt_u2s   = t_u2s < 0;
        t_mux    = (ua8[3:0] == ub8[3:0]) ? ua8[3:0] : ub8[3:0];
        lt_mux   = t_mux < 0;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            add9_o     <= '0;
            not9_o     <= '0;
            mux9_o     <= '0;
            castnot9_o <= '0;
            neg9_o     <= '0;
            andor9_o   <= '0;
            retnot9_o  <= '0;
            actual9_o  <= '0;
            cnt        <= '0;
        end else begin
            add9_o     <= add9;
            not9_o     <= not9;
            mux9_o     <= mux9;
            castnot9_o <= castnot9;
            neg9_o     <= neg9;
            andor9_o   <= andor9;
            retnot9_o  <= retnot9;
            actual9_o  <= actual9;
            cnt        <= cnt_n;
        end
    end

    always_ff @(posedge clk) begin
        sand9_o    <= sand9;
        uxor9_o    <= uxor9;
        mixed9_o   <= mixed9;
        low4_o     <= low4;
        sadd9_o    <= sadd9;
        part_o     <= part;
        struct_o   <= st;
        castadd9_o <= castadd9;
        acc9_o     <= acc9;
        yadd16_o   <= y16;
        zand16_o   <= z16;
        cat_o      <= {co, cs};
        pst_o      <= p9;
        ys_o       <= ys;
        shl_o      <= shl;
        asr_o      <= asr;
        lt_cat_o   <= lt_cat;
        lt_u2s_o   <= lt_u2s;
        lt_mux_o   <= lt_mux;
    end

    assign cnt_o = cnt;

endmodule
