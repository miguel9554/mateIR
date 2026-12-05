// Constant-evaluator probes must not reject legal RTL. A zero replication inside a
// concatenation with a positive-size operand has size zero (IEEE 1800-2023 11.4.12.1), in
// either operand order.
module const_eval_zero_repl_probe #(
    parameter int W = 8
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a,
    input  wire [7:0]  b,
    output logic [7:0] o_first,
    output logic [7:0] o_last
);
  logic [7:0] first_c, last_c;

  always_comb begin
    if ({{(W-8){1'b0}}, a} == b) first_c = a + 8'd1;
    else                         first_c = a ^ b;

    if (b == {a, {(W-8){1'b0}}}) last_c = a - 8'd1;
    else                         last_c = a & b;
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      o_first <= 8'd0;
      o_last  <= 8'd0;
    end else begin
      o_first <= first_c;
      o_last  <= last_c;
    end
  end
endmodule
