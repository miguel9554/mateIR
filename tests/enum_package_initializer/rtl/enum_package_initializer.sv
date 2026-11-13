// Enum members initialized from package constants, for both an inline
// anonymous enum and a typedef enum.
module enum_package_initializer (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [1:0] sel,
    output logic [3:0] y_inline,
    output logic [3:0] y_typedef
);
  import enum_package_initializer_pkg::*;

  typedef enum logic [1:0] {T0 = 0, T1 = K_ONE, T2 = enum_package_initializer_pkg::K_TWO, T3 = K_THREE} t_e;

  enum logic [1:0] {S0 = 0, S1 = enum_package_initializer_pkg::K_ONE,
                    S2 = enum_package_initializer_pkg::K_TWO, S3 = K_THREE} st;
  t_e tt;

  logic [3:0] acc_i, acc_t;

  always_comb begin
    st = S0;
    tt = T0;
    case (sel)
      2'd1: begin st = S1; tt = T1; end
      2'd2: begin st = S2; tt = T2; end
      2'd3: begin st = S3; tt = T3; end
      default: ;
    endcase
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      acc_i <= 4'd0;
      acc_t <= 4'd0;
    end else begin
      acc_i <= acc_i + {2'b00, st} + (st == S2 ? 4'd5 : 4'd0);
      acc_t <= acc_t ^ {2'b00, tt} ^ (tt == T3 ? 4'd9 : 4'd0);
    end
  end

  assign y_inline  = acc_i;
  assign y_typedef = acc_t;
endmodule
