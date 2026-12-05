// `return v;` assigns the function result (IEEE 1800-2023 13.4.1); an integer value cannot be
// assigned to an enum without a cast (6.19.3), same as `f = v;`.
module enum_return_integer_fail(input logic clk, input logic [1:0] x, output logic [1:0] o);
  typedef enum logic [1:0] {A, B, C} e_t;
  function automatic e_t f(input logic [1:0] v); return v; endfunction
  always_ff @(posedge clk) o <= f(x);
endmodule
