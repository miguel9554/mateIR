/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// A parenthesized cast target is a constant width expression (IEEE 1800-2023 6.24.1): a
// parameter, a struct constant member, a sum, and the forms Cheshire uses.
module cast_paren_width (
    input  wire              clk,
    input  wire              rst_n,
    input  wire        [7:0] u8,
    input  wire        [7:0] v8,
    input  wire signed [3:0] s4,
    input  wire        [3:0] u4,
    output reg [4:0] o_n,
    output reg [5:0] o_pw,
    output reg signed [9:0] o_pws,
    output reg [6:0] o_ab,
    output reg [8:0] o_sum,
    output reg [8:0] o_lvl,
    output reg [15:0] o_i0,
    output reg signed [31:0] o_cb,
    output reg [15:0] o_c16,
    output reg signed [15:0] o_cs
);
    typedef struct packed { int unsigned W; int unsigned D; } cfg_t;
    localparam cfg_t P = '{W: 6, D: 3};
    localparam int N = 5;
    localparam int A = 3;
    localparam int B = 4;
    localparam int NumLevels = 3;
    localparam int i0 = -2;

    localparam logic [15:0] C16 = (16)'(i0);                  // a signed operand keeps its sign: 16'hFFFE
    localparam logic [(A+B)-1:0] C_AB = (A+B)'(9'h1A5);        // 7 bits: 7'h25
    localparam logic [5:0] C_PW = (P.W)'(4'sb1010);           // sign-extends: 6'b111010
    localparam int C_BITS = $bits((N)'(i0));                  // 5

    if (C16 != 16'hFFFE)    begin : g_chk_16   $fatal(1, "(16)'(i0)");       end
    if (C_AB != 7'h25)      begin : g_chk_ab   $fatal(1, "(A+B)'(9'h1A5)");  end
    if (C_PW != 6'b111010)  begin : g_chk_pw   $fatal(1, "(P.W)'(4'sb1010)"); end
    if (C_BITS != 5)        begin : g_chk_bits $fatal(1, "$bits((N)'(i0))"); end

    wire [8:0] lvl;
    for (genvar j = 0; j < NumLevels; j++) begin : g_lvl
        assign lvl[j*3 +: 3] = (NumLevels)'(unsigned'(j)) ^ u8[2:0];
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_n <= '0; o_pw <= '0; o_pws <= '0; o_ab <= '0; o_sum <= '0;
        end else begin
            o_n <= (N)'(u8);                 // truncates
            o_pw <= (P.W)'(u4);              // zero-extends
            o_pws <= (A+B+A)'(s4);           // sign-extends
            o_ab <= (A+B)'(u8);
            o_sum <= (N+4)'(u8 + v8);        // the carry survives
        end
    end
    always @(posedge clk) begin
        o_lvl <= lvl;
        o_i0 <= (16)'(i0);
        o_cb <= C_BITS;
        o_c16 <= C16;
        o_cs <= (16)'(s4);
    end
endmodule
