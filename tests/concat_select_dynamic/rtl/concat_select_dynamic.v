/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// A select on a concatenation (IEEE 1800-2023 11.5.1): the operand is an unsigned vector of the
// summed operand widths; the index is self-determined.
module concat_select_dynamic (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in,
    input  wire [2:0] k,
    output reg        o_ar,
    output reg        o_n
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) o_ar <= 1'b0;
        else        o_ar <= {in[3:0], in[7:4]}[k];
    end
    always @(posedge clk) begin
        o_n <= {in[3:0], in[7:4]}[k] ^ in[0];
    end
endmodule
