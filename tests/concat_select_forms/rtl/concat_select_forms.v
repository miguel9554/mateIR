/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// Selects whose operand or index is an expression: concatenation and replication selects with
// dynamic indices, and compound selectors (`x[i+1]`, `m[i+j][k-1]`), each index self-determined.
module concat_select_forms (
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [7:0] a,
    input  wire  [7:0] b,
    input  wire  [3:0] i4,
    input  wire  [2:0] i3,
    input  wire  [1:0] i2,
    input  wire  [1:0] j2,
    output reg         o_cat,
    output reg         o_rep,
    output reg   [3:0] o_low,
    output reg         o_p1,
    output reg         o_m1,
    output reg         o_mm,
    output reg         o_win
);
    logic [15:0] x;
    logic [7:0][7:0] m;
    assign x = {a, b};
    assign m = {a, b, b, a, a, b, b, a};
    wire [2:0] i3o = i3 | 3'd1;
    wire [1:0] i2s = {1'b0, i2[0]};   // i2s + j2s cannot overflow its 2 bits
    wire [1:0] j2s = {1'b0, j2[0]};
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_cat <= 1'b0;
            o_rep <= 1'b0;
            o_low <= 4'h0;
            o_p1  <= 1'b0;
        end else begin
            o_cat <= {a, b}[i4];
            o_rep <= {4{a[1:0]}}[i3];
            o_low <= {a, b}[3:0];
            o_p1  <= x[i3 + 1];
        end
    end
    always @(posedge clk) begin
        o_m1  <= x[i3o - 1];
        o_mm  <= m[i2s + j2s][i3o - 1];
        o_win <= {a, b}[{1'b0, i3} +: 4] == 4'd5;
    end
endmodule
