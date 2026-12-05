// Constants wider than 64 bits in the DFG builder's constant consumers (Step T3a.4d): case items
// of a 71-bit enum and a 70-bit selector, a casez pattern of 36 unsized digits, wide sized
// wildcard patterns, a wide constant if-predicate, '1 fills of wide targets and wide flop
// declaration initializers.
module wide_constants_case_fill (
    input  wire          clk,
    input  wire          rst_n,
    input  wire    [6:0] din,
    output logic   [7:0] enum_y,
    output logic   [7:0] item70_y,
    output logic   [7:0] casez36_y,
    output logic   [7:0] casez70_y,
    output logic   [6:0] if_y,
    output logic  [99:0] fill_q,
    output logic  [99:0] init_q,
    output logic  [99:0] pat_q,
    output logic  [99:0] ones_y,
    output logic  [99:0] sel_ones_y,
    output logic  [99:0] cast_ones_y
);

  // A case over a 71-bit enum.
  typedef enum logic [70:0] {
    E0 = 71'h00_0000_0000_0000_0000,
    E1 = 71'h40_0000_0000_0000_0001,
    E2 = 71'h7F_FFFF_FFFF_FFFF_FFFF,
    E3 = 71'h12_3456_789A_BCDE_F012
  } wide_e;

  wide_e st;
  always_comb begin
    case (din[1:0])
      2'd0:    st = E0;
      2'd1:    st = E1;
      2'd2:    st = E2;
      default: st = E3;
    endcase
  end

  always_comb begin
    case (st)
      E0:      enum_y = 8'h10;
      E1:      enum_y = 8'h21;
      E2:      enum_y = 8'h32;
      default: enum_y = 8'h43;
    endcase
  end

  // 70-bit constant case items.
  logic [69:0] s70;
  assign s70 = {din[5:0], 64'hDEAD_BEEF_0000_0001};
  always_comb begin
    case (s70)
      70'h3F_DEAD_BEEF_0000_0001: item70_y = 8'hA1;
      70'h01_DEAD_BEEF_0000_0001: item70_y = 8'hB2;
      70'h20_DEAD_BEEF_0000_0001: item70_y = 8'hC3;
      default:                    item70_y = 8'h0F;
    endcase
  end

  // A casez pattern of 36 unsized binary digits (36 bits wide, not cut to 32): matches only
  // when din[6:3] == 0, din[2] == 1 and din[0] == 0.
  logic [39:0] s40;
  assign s40 = {din[6:3], din[2], din[1], din[0], 1'b0, 32'hA5A5_A5A5};
  always_comb begin
    casez (s40)
      'b1?0?_1010_0101_1010_0101_1010_0101_1010_0101: casez36_y = 8'h5A;
      default:                                         casez36_y = 8'h00;
    endcase
  end

  // Sized wildcard patterns wider than 64 bits; the second pads its leftmost '?' up to 70 bits.
  logic [69:0] t70;
  assign t70 = {2'b00, din[3:0], 64'hDEAD_BEEF_0000_0001};
  always_comb begin
    casez (t70)
      70'h3_DEAD_BEEF_????_0001: casez70_y = 8'h77;
      70'h?_BEEF_????_0001:      casez70_y = 8'h88;
      default:                   casez70_y = 8'h99;
    endcase
  end

  // A constant if-predicate wider than 64 bits.
  localparam logic [69:0] WIDE_P = 70'h20_0000_0000_0000_0000;
  always_comb begin
    if (WIDE_P) if_y = din;
    else        if_y = ~din;
  end

  // '1 as the reset value of a 100-bit async-reset flop.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) fill_q <= '1;
    else        fill_q <= {fill_q[98:0], din[0]};
  end

  // 100-bit flop declaration initializers: a fill and a non-trivial pattern.
  logic [99:0] init_r = '1;
  logic [99:0] pat_r  = 100'h5_A5A5_A5A5_0123_4567_89AB_CDEF;
  always_ff @(posedge clk) begin
    if (din == 7'd5)      init_r <= {init_r[98:0], 1'b0};
    if (din[2:0] == 3'd6) pat_r  <= ~pat_r;
  end
  assign init_q = init_r;
  assign pat_q  = pat_r;

  // '1 filling 100-bit targets.
  assign ones_y      = '1;
  assign sel_ones_y  = din[0] ? '1 : 100'h0;
  assign cast_ones_y = 100'('1);

endmodule
