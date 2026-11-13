// Package-qualified constants as static select indices: RHS bit select, LHS
// flop bit select, and indexed part select.
module package_const_index (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a,
    input  wire        d,
    output logic       o_bit,
    output logic [7:0] o_lhs,
    output logic [1:0] o_part,
    output logic [2:0] o_part_w,
    output logic       o_free_bit
);
  logic [7:0] r;
  logic [7:0] r_free;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      o_bit    <= 1'b0;
      r        <= 8'd0;
      o_part   <= 2'd0;
      o_part_w <= 3'd0;
    end else begin
      o_bit    <= a[index_pkg::I];
      r        <= a;
      r[index_pkg::I] <= d;
      o_part   <= a[index_pkg::I +: 2];
      o_part_w <= a[7 -: index_pkg::W];
    end
  end

  always_ff @(posedge clk) begin
    r_free <= a;
    r_free[index_pkg::I] <= d;
    o_free_bit <= r_free[index_pkg::I];
  end

  assign o_lhs = r ^ r_free;
endmodule
