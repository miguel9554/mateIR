// Each output is a whole package constant XORed with a replicated input, so
// every bit of every constant is observable and compared against Verilator.
module packed_array_pattern_pkg_const
  import pattern_pkg::*;
(
    input  wire         clk,
    input  wire         rst_n,
    input  wire   [3:0] din,
    output logic [63:0] shift_q,
    output logic [63:0] shift_cat_q,
    output logic [31:0] asc_q,
    output logic [23:0] nested_q,
    output logic [31:0] filled_q,
    output logic [23:0] filled_nested_q,
    output logic        same_q
);

  // Async-reset flops.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      shift_q     <= '0;
      shift_cat_q <= '0;
      asc_q       <= '0;
      same_q      <= 1'b0;
    end else begin
      shift_q     <= SHIFT_ROWS     ^ {16{din}};
      shift_cat_q <= SHIFT_ROWS_CAT ^ {16{din}};
      asc_q       <= ASCENDING      ^ {8{din}};
      same_q      <= (SHIFT_ROWS == SHIFT_ROWS_CAT) ^ din[0];
    end
  end

  // Flops without reset.
  always_ff @(posedge clk) begin
    nested_q        <= NESTED        ^ {6{din}};
    filled_q        <= FILLED        ^ {8{din}};
    filled_nested_q <= FILLED_NESTED ^ {6{din}};
  end

endmodule
