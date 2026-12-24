module external_struct_array_parameter_fail(input logic clk, input logic [15:0] x, output logic [15:0] y);
  localparam p::arr_t Q = '{8'h12, 8'h34};
  logic [15:0] o; bb #(.P(Q)) u(.clk(clk), .i(x), .o(o));
  always_ff @(posedge clk) y <= o;
endmodule
