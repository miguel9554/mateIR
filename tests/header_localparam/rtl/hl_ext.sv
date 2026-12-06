// External (black-box) module with a header localparam. The initial block is a construct
// mate does not lower, so only the header is extracted and the DPI wrapper instantiates
// this module for real; the wrapper must not try to override Aw.
module hl_ext #(
    parameter int Depth = 16,
    localparam int Aw = $clog2(Depth)
) (
    input  wire          clk,
    input  wire [Aw-1:0] addr,
    input  wire [7:0]    d,
    output wire [7:0]    q
);
  logic [7:0] q_r;
  initial q_r = '0;
  always @(posedge clk) q_r <= (d ^ {3'b0, addr}) + 8'(Aw) + 8'd1;
  assign q = q_r;
endmodule
