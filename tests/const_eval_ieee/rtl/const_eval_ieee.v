/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Constant expressions follow IEEE 1800-2023 sizing (11.6) and sign (11.8) rules: operands
// are evaluated at the expression's context width with the sign of its operands, compare
// operands share one context, concat operands and shift counts are self-determined, and
// values wider than 64 bits are exact.
module const_eval_ieee (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  u,
    output reg  [31:0] x_o,    // 4'shF + 1               -> 0
    output reg  [31:0] e_o,    // (4'hF + 4'h1) == 0      -> 16 == 0 at 32 bits
    output reg  [31:0] l_o,    // -1 < 4'd1               -> 0 (unsigned compare)
    output reg  [31:0] d_o,    // -1 / 2'd2               -> 2147483647
    output reg  [31:0] m_o,    // -7 % 2                  -> -1
    output reg  [31:0] s_o,    // 4'(-1)                  -> -1 (size cast keeps the sign)
    output reg  [3:0]  w_o,    // (128'h1 << 100)[100:97] -> 4'b1000
    output reg  [7:0]  k_o,    // {4'h1 + 4'h1, 4'h0}     -> 8'h20
    output reg  [7:0]  p_o,    // [7:0] P = 4'hF + 4'h1   -> 16
    output reg  [31:0] b_o,    // $bits(4'h1 + 8'h2)      -> 8
    output reg  [15:0] r_o,    // {5{16'hA5C3}}[79:64]    -> 16'hA5C3
    output reg  [31:0] q_o,    // 2 ** 10 - 3 ** 2        -> 1015
    // Constant / % ** in DFG expressions are evaluated at the context width and sign.
    output reg  [7:0]  g1_o,   // (4'hF + 4'h1) / 4'd1 into 8 bits  -> 16
    output reg  [7:0]  g2_o,   // 4'd2 ** 4'd4 into 8 bits          -> 16
    output reg  [8:0]  g3_o,   // (8'd255 + 8'd1) / 2 into 9 bits   -> 128
    output reg  [7:0]  g4_o,   // -4'sd4 / 4'sd2 + u (unsigned)     -> 126 + u
    output reg  [7:0]  gc_o    // generate case (4'hF) 4'shF: match -> 8'hA5
);
    localparam int       X = 4'shF + 1;
    localparam int       E = ((4'hF + 4'h1) == 0);
    localparam int       L = (-1 < 4'd1);
    localparam int       D = -1 / 2'd2;
    localparam int       M = -7 % 2;
    localparam int       S = 4'(-1);
    localparam [127:0]   W = 128'h1 << 100;
    localparam [3:0]     WS = W[100:97];
    localparam [7:0]     K = {4'h1 + 4'h1, 4'h0};
    localparam [7:0]     P = 4'hF + 4'h1;
    localparam int       B = $bits(4'h1 + 8'h2);
    localparam [79:0]    R = {5{16'hA5C3}};
    localparam [15:0]    RS = R[79:64];
    localparam int       Q = 2 ** 10 - 3 ** 2;
    localparam [3:0]     PU = 4'hF;

    wire [7:0] g1 = (4'hF + 4'h1) / 4'd1;
    wire [7:0] g2 = 4'd2 ** 4'd4;
    wire [8:0] g3 = (8'd255 + 8'd1) / 2;
    wire [7:0] g4 = -4'sd4 / 4'sd2 + u;
    wire [7:0] gc;
    // The selector and items share one context (4 bits, unsigned): 4'shF matches 4'hF.
    generate
        case (PU)
            4'shF:   begin : g_hit  assign gc = 8'hA5; end
            default: begin : g_miss assign gc = 8'h00; end
        endcase
    endgenerate

    // async reset flops
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            x_o <= 32'h0;
            e_o <= 32'h0;
            l_o <= 32'h0;
            d_o <= 32'h0;
            m_o <= 32'h0;
            s_o <= 32'h0;
        end else begin
            x_o <= X ^ {24'h0, u};
            e_o <= E ^ {24'h0, u};
            l_o <= L ^ {24'h0, u};
            d_o <= D ^ {24'h0, u};
            m_o <= M ^ {24'h0, u};
            s_o <= S ^ {24'h0, u};
        end
    end

    // flops without reset
    always @(posedge clk) begin
        w_o <= WS ^ u[3:0];
        k_o <= K ^ u;
        p_o <= P ^ u;
        b_o <= B ^ {24'h0, u};
        r_o <= RS ^ {8'h0, u};
        q_o <= Q ^ {24'h0, u};
        g1_o <= g1 ^ u;
        g2_o <= g2 ^ u;
        g3_o <= g3 ^ {1'b0, u};
        g4_o <= g4;
        gc_o <= gc ^ u;
    end
endmodule
