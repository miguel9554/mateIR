/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// Constant bit and part selects on a concatenation and on a replication.
module concat_select_static (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in,
    output reg        o_bit,
    output reg  [3:0] o_part,
    output reg        o_rep,
    output reg  [3:0] o_repp
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_bit <= 1'b0;
            o_part <= 4'h0;
        end else begin
            o_bit  <= {in[3:0], in[7:4]}[5];
            o_part <= {in[3:0], in[7:4]}[6:3];
        end
    end
    always @(posedge clk) begin
        o_rep  <= {3{in[1:0]}}[4];
        o_repp <= {3{in[1:0]}}[5:2];
    end
endmodule
