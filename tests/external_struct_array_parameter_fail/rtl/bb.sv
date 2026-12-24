module bb #(parameter p::arr_t P = '{8'h12, 8'h34}) (input logic clk, input logic [15:0] i, output logic [15:0] o);
  assign o = i ^ {P[0], P[1]};
endmodule
