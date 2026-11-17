/* verilator lint_off WIDTHEXPAND */
// assign_width_conversion.sv
// A narrower integral value assigned to a wider target is extended by the VALUE's own sign
// (IEEE 1800-2023 §10.7), never by the target's: zero-extended when unsigned, sign-extended
// when signed. Covers assignments, a function return, and widening size casts.

module assign_width_conversion (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [33:0] in,
    input  logic [7:0]  ua8,
    input  logic signed [7:0] sa8,

    output logic [31:0] ki_o,
    output logic [8:0]  u_from_s_o,
    output logic signed [8:0] s_from_u_o,
    output logic signed [8:0] s_from_s_o,
    output logic [8:0]  u_from_u_o,
    output logic [31:0] ret_o,
    output logic [8:0]  cast_s_o,
    output logic [8:0]  cast_u_o,
    output logic signed [8:0] cast_ss_o,
    output logic [3:0]  narrow_o,
    output logic [11:0] const_o,
    output logic signed [11:0] sconst_o,
    output logic [11:0] sconst_u_o,
    output logic [8:0]  carry_o,
    output logic [11:0] trunc_const_o,
    output logic [11:0] unsigned_const_o,
    output logic [11:0] t12_o
);

    function automatic logic [31:0] sext_ret(input logic [7:0] a);
        return $signed(a);
    endfunction

    function automatic logic [31:0] zext_ret(input logic [7:0] a);
        return a;
    endfunction

    int          ki;
    logic [8:0]  u_from_s;
    logic signed [8:0] s_from_u;
    logic signed [8:0] s_from_s;
    logic [8:0]  u_from_u;
    logic [31:0] ret;
    logic [8:0]  cast_s;
    logic [8:0]  cast_u;
    logic signed [8:0] cast_ss;
    logic [3:0]  narrow;
    logic [11:0] cnst;
    logic signed [11:0] scnst;
    logic [11:0] scnst_u;
    logic [8:0]  carry;
    logic [11:0] trunc_const;
    logic [11:0] unsigned_const;
    logic [11:0] t12;

    always_comb begin
        ki       = in[33:32];
        u_from_s = sa8;
        s_from_u = ua8;
        s_from_s = sa8;
        u_from_u = ua8;
        ret      = sext_ret(ua8) ^ zext_ret(~ua8);
        cast_s   = 9'(sa8);
        cast_u   = 9'(ua8);
        cast_ss  = 9'(sa8);
        narrow   = sa8;
        cnst     = $signed(4'b1111);
        scnst    = $signed(4'b1010);
        scnst_u  = 4'sb1010;
        // the operand of a size cast is evaluated at the cast width: the carry is kept
        carry          = 9'(ua8 + in[7:0]);
        trunc_const    = 4'(8'hFF);
        unsigned_const = $unsigned(4'sb1010);
        t12            = sa8;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            ki_o       <= '0;
            u_from_s_o <= '0;
            s_from_u_o <= '0;
            s_from_s_o <= '0;
            u_from_u_o <= '0;
            ret_o      <= '0;
        end else begin
            ki_o       <= ki;
            u_from_s_o <= u_from_s;
            s_from_u_o <= s_from_u;
            s_from_s_o <= s_from_s;
            u_from_u_o <= u_from_u;
            ret_o      <= ret;
        end
    end

    always_ff @(posedge clk) begin
        cast_s_o   <= cast_s;
        cast_u_o   <= cast_u;
        cast_ss_o  <= cast_ss;
        narrow_o   <= narrow;
        const_o    <= cnst;
        sconst_o   <= scnst;
        sconst_u_o <= scnst_u;
        carry_o          <= carry;
        trunc_const_o    <= trunc_const;
        unsigned_const_o <= unsigned_const;
        t12_o            <= t12;
    end

endmodule
