// Parameters wider than 64 bits used in constant `if` predicates. The int64
// constant evaluator cannot represent them, so the `if` is lowered as a
// dynamic branch merge; constant folding must still give correct hardware.
module wide_param_const_if #(
    parameter logic [99:0] K_NZ   = 100'h8_0000_0000_0000_0000_0000_0001,  // bit 99 and bit 0 set
    parameter logic [99:0] K_ZERO = 100'd0,
    parameter logic [99:0] K_BIT  = 100'h1_0000_0000_0000_0000_0000       // only bit 80 set
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a,
    input  wire [7:0]  b,
    output logic [7:0] o_ne_true,
    output logic [7:0] o_ne_false,
    output logic [7:0] o_bit_true,
    output logic [7:0] o_bit_false,
    output logic [7:0] o_free
);
  logic [7:0] ne_true_c, ne_false_c, bit_true_c, bit_false_c;

  always_comb begin
    if (K_NZ != 0) ne_true_c = a + b;
    else           ne_true_c = a ^ b;

    if (K_ZERO != 0) ne_false_c = a + b;
    else             ne_false_c = a & b;

    if (K_BIT[80]) bit_true_c = a | b;
    else           bit_true_c = a - b;

    if (K_BIT[79]) bit_false_c = a | b;
    else           bit_false_c = a - b;
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      o_ne_true   <= 8'd0;
      o_ne_false  <= 8'd0;
      o_bit_true  <= 8'd0;
      o_bit_false <= 8'd0;
    end else begin
      o_ne_true   <= ne_true_c;
      o_ne_false  <= ne_false_c;
      o_bit_true  <= bit_true_c;
      o_bit_false <= bit_false_c;
    end
  end

  always_ff @(posedge clk) begin
    if (K_NZ[99]) o_free <= a ^ {a[3:0], b[7:4]};
    else          o_free <= b;
  end
endmodule
