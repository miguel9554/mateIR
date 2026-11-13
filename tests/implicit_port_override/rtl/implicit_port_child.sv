module implicit_port_child (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    input  wire [3:0] b,
    input  wire [3:0] c,
    output logic [3:0] y
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) y <= 4'd0;
    else        y <= (a & b) ^ c;
  end
endmodule
