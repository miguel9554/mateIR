// `.*` connects same-named signals; explicit connections (before or after the
// `.*`) override it, including an output port.
module implicit_port_override (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    input  wire [3:0] b,
    input  wire [3:0] c_top,
    output logic [3:0] y0,
    output logic [3:0] y1,
    output logic [3:0] y_free
);
  wire [3:0] c = ~c_top;
  wire [3:0] y;

  implicit_port_child u0 (.*, .c(c_top), .y(y0));
  implicit_port_child u1 (.y(y1), .*, .b(c_top));
  implicit_port_child u2 (.*);

  always_ff @(posedge clk) y_free <= y ^ y0 ^ y1;
endmodule
