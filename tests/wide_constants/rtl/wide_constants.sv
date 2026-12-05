// Constants wider than 64 bits used as data: parameters, literals, folded
// expressions, a wide comparison, and wide MUX arms.
module wide_constants #(
    parameter logic [127:0] KEY = 128'h0123_4567_89AB_CDEF_FEDC_BA98_7654_3210,
    parameter logic signed [95:0] NEG = -96'sd5
) (
    input  wire          clk,
    input  wire          rst_n,
    input  wire    [3:0] din,
    output logic [127:0] key_q,
    output logic [127:0] folded_q,
    output logic [127:0] cat_q,
    output logic  [95:0] neg_q,
    output logic [127:0] arm_q,
    output logic         eq_q
);

  localparam logic [127:0] MASK = 128'hFFFF_0000_FFFF_0000_0F0F_0F0F_00FF_00FF;
  // Data-path expression of constants only: constant_fold must fold it to one
  // CONST with bits set above 64. (Elaboration-time arithmetic on wide
  // parameters, e.g. a localparam KEY ^ MASK, is a separate limitation.)
  logic [127:0] folded;
  assign folded = KEY ^ MASK;

  logic [127:0] din_wide;
  assign din_wide = {32{din}};

  logic [127:0] arm;
  always_comb begin
    case (din[1:0])
      2'd0:    arm = KEY;
      2'd1:    arm = MASK;
      2'd2:    arm = 128'hAAAA_BBBB_CCCC_DDDD_EEEE_FFFF_0000_1111;
      default: arm = KEY;
    endcase
  end

  // Async-reset flops (reset values fit in 64 bits).
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      key_q    <= '0;
      folded_q <= '0;
      eq_q     <= 1'b0;
    end else begin
      key_q    <= KEY ^ din_wide;
      folded_q <= folded ^ din_wide;
      eq_q     <= ((din_wide | KEY) == 128'h0123_4567_89AB_CDEF_FEDC_BA98_7654_3210)
                  ^ (KEY == {64'h0123_4567_89AB_CDEF, 64'hFEDC_BA98_7654_3210});
    end
  end

  // Flops without reset.
  always_ff @(posedge clk) begin
    cat_q <= {64'hDEAD_BEEF_0123_4567, 64'h89AB_CDEF_FEDC_BA98} + din_wide;
    neg_q <= NEG + {92'd0, din};
    arm_q <= arm;
  end

endmodule
