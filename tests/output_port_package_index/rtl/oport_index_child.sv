module oport_index_child (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    output logic      o
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) o <= 1'b0;
    else        o <= ^a;
  end
endmodule
