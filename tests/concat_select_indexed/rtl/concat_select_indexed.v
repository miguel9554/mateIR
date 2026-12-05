/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// Indexed part-selects on a concatenation and on a replication. The index is limited to the
// range where the window stays inside the operand.
module concat_select_indexed (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in,
    input  wire [3:0] k,
    output reg  [1:0] o_up,
    output reg  [1:0] o_dn,
    output reg  [2:0] o_rep
);
    wire [3:0] ks  = (k > 4'd6) ? 4'd6 : k;
    wire [3:0] ksr = (k > 4'd3) ? 4'd3 : k;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_up <= 2'h0;
            o_dn <= 2'h0;
        end else begin
            o_up <= {in[3:0], in[7:4]}[ks +: 2];
            o_dn <= {in[3:0], in[7:4]}[(ks + 4'd1) -: 2];
        end
    end
    always @(posedge clk) begin
        o_rep <= {3{in[1:0]}}[ksr +: 3];
    end
endmodule
