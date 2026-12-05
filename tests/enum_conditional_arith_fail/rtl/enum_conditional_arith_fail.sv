// An enum arm of a conditional under arithmetic is an enum operand of that operator, same as
// `{e1 + 1}`: rejected.
module enum_conditional_arith_fail(input logic clk, input logic c, output logic [2:0] o);
  typedef enum logic [1:0] {E_A, E_B} e_t;
  assign o = {(c ? E_A : E_B) + 1};
endmodule
