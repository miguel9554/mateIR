// Package constants of packed multi-dimensional type initialized with
// assignment patterns. For a packed array, '{a, b, ...} places the first item
// in the most significant element, so it is bit-for-bit {a, b, ...}.
package pattern_pkg;

  // Ordered pattern, 16 x 4-bit (the prim_cipher_pkg PRINCE shape).
  parameter logic [15:0][3:0] SHIFT_ROWS = '{4'hF, 4'hA, 4'h5, 4'h0,
                                             4'hB, 4'h6, 4'h1, 4'hC,
                                             4'h7, 4'h2, 4'hD, 4'h8,
                                             4'h3, 4'hE, 4'h9, 4'h4};

  // Same values through a plain concatenation, as the reference.
  parameter logic [15:0][3:0] SHIFT_ROWS_CAT = {4'hF, 4'hA, 4'h5, 4'h0,
                                                4'hB, 4'h6, 4'h1, 4'hC,
                                                4'h7, 4'h2, 4'hD, 4'h8,
                                                4'h3, 4'hE, 4'h9, 4'h4};

  // Ascending outer range: the first item still lands in the MSB element,
  // which is index [0] here.
  /* verilator lint_off ASCRANGE */
  parameter logic [0:3][7:0] ASCENDING = '{8'h11, 8'h22, 8'h33, 8'h44};
  /* verilator lint_on ASCRANGE */

  // Nested ordered pattern over three packed dimensions.
  parameter logic [1:0][2:0][3:0] NESTED = '{'{4'h1, 4'h2, 4'h3},
                                             '{4'h4, 4'h5, 4'h6}};

  // Default patterns. IEEE 1800 10.9.1 does not descend into a packed
  // element, so in FILLED_NESTED each 8-bit [1:0][3:0] element takes 4'h5
  // zero-extended (8'h05), not 8'h55.
  parameter logic [7:0][3:0] FILLED = '{default: 4'hA};
  /* verilator lint_off WIDTHEXPAND */
  parameter logic [2:0][1:0][3:0] FILLED_NESTED = '{default: 4'h5};
  /* verilator lint_on WIDTHEXPAND */

endpackage
