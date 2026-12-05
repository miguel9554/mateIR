/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// An input actual is assigned to its formal (IEEE 1800-2023 13.5): narrower actuals are extended
// by their own sign, wider ones truncated, so reads of the formal (selects, case) see the
// formal's width.
module function_actual_conversion (
    input  wire              clk,
    input  wire              rst_n,
    input  wire        [3:0] u4,
    input  wire        [3:0] v4,
    input  wire signed [3:0] s4,
    input  wire       [15:0] u16,
    input  wire        [2:0] k,
    output reg               bit_o,
    output reg         [1:0] case_o,
    output reg         [7:0] sext_o,
    output reg         [7:0] trunc_o,
    output reg         [7:0] arith_o,
    output reg         [7:0] struct_o,
    output reg         [3:0] sret_o
);
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } st_t;
    st_t sv;
    assign sv = {u4, v4};

    function automatic logic pick(input logic [7:0] a, input logic [2:0] i);
        pick = a[i];
    endfunction

    function automatic logic [1:0] classify(input logic [7:0] a);
        case (a)
            8'd3:    classify = 2'd1;
            8'd9:    classify = 2'd2;
            8'd250:  classify = 2'd3;   // reachable only if a narrower actual were sign-extended
            default: classify = 2'd0;
        endcase
    endfunction

    function automatic logic [7:0] ident(input logic [7:0] a);
        ident = a;
    endfunction

    function automatic logic [7:0] inc(input logic [7:0] a);
        inc = a + 8'd1;
    endfunction

    function automatic logic [7:0] flat(input st_t st);
        flat = st;
    endfunction

    function automatic st_t mk(input logic [7:0] v);
        mk = v;
    endfunction

    st_t sr;
    assign sr = mk({v4, u4});

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            bit_o   <= 1'b0;
            case_o  <= 2'd0;
            sext_o  <= 8'd0;
            trunc_o <= 8'd0;
            arith_o <= 8'd0;
            struct_o <= 8'd0;
            sret_o <= 4'd0;
        end else begin
            bit_o   <= pick(u4, k);          // 4-bit actual zero-extended; a[7:4] read as 0
            case_o  <= classify(u4);         // 8-bit case on a 4-bit actual
            sext_o  <= ident(s4);            // signed actual sign-extended into the formal
            trunc_o <= inc(u16);             // 16-bit actual truncated to 8
            arith_o <= ident(u4 + v4);       // context-determined actual (Step T3a guard)
            struct_o <= flat(sv);            // packed-struct formal, bound flattened
            sret_o <= sr.hi;                 // struct return value, read by member
        end
    end
endmodule
