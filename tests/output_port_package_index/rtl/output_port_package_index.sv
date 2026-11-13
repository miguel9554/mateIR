// Output port connected to a bit select whose index is a package constant.
module output_port_package_index (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] a,
    output logic [3:0] y,
    output logic [3:0] y_free
);
  wire [3:0] x;
  assign x[0] = a[0];
  assign x[1] = a[1];
  assign x[3] = a[3];

  oport_index_child u_child (.clk(clk), .rst_n(rst_n), .a(a), .o(x[oport_index_pkg::I]));

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) y <= 4'd0;
    else        y <= x;
  end

  always_ff @(posedge clk) y_free <= x ^ a;
endmodule
