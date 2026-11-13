// Constant-evaluator limitations must make a probe fall back to the dynamic
// path, not reject valid RTL. Each predicate below is legal SV that the int64
// evaluator cannot (or need not) fold: $signed/$unsigned calls, a 32-bit
// parameter replicated past 64 bits, and a >64-bit width cast.
module const_eval_unsupported_dynamic #(
    parameter logic [31:0] P = 32'd5
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [7:0]  a,
    input  wire [7:0]  s,
    input  wire [2:0]  i,
    output logic [7:0] o_sys,
    output logic [7:0] o_case,
    output logic [7:0] o_rep,
    output logic [7:0] o_wcast
);
  logic [7:0] sys_c, case_c, rep_c, wcast_c;

  always_comb begin
    sys_c = 8'd0;
    if ($signed(a) < $signed(8'd0)) sys_c = {7'd0, a[$unsigned(i)]};
    else                sys_c = a ^ 8'h5A;

    case ($unsigned(s))
      8'd0:    case_c = 8'h11;
      8'd1:    case_c = 8'h22;
      default: case_c = a + s;
    endcase

    if ({3{P}} != 0) rep_c = a + 8'd1;
    else             rep_c = a - 8'd1;

    if (100'(P) != 0) wcast_c = a ^ s;
    else              wcast_c = a & s;
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      o_sys   <= 8'd0;
      o_case  <= 8'd0;
      o_rep   <= 8'd0;
      o_wcast <= 8'd0;
    end else begin
      o_sys   <= sys_c;
      o_case  <= case_c;
      o_rep   <= rep_c;
      o_wcast <= wcast_c;
    end
  end
endmodule
