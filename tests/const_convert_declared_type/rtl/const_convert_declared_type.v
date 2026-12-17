// Constants take the declared type of their declaration (IEEE 1800-2023 10.7, 10.8): the value
// is truncated, or extended by the SOURCE's signedness, and the result has the target type.
// Each constant is checked against a hand-derived literal at elaboration, then driven to y.
/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
package cvt_pkg;
  localparam int PI = 300;                // 32'h0000012C
  localparam logic [7:0] PT = PI;         // truncated: 8'h2C
  localparam logic signed [3:0] PS = -2;  // 4'hE
  localparam logic [7:0] PX = PS;         // sign-extended by the source: 8'hFE
  typedef enum logic [3:0] {EA = 4'd1, EB = 4'd9} e4_t;
endpackage

module cvt_sub #(
    parameter logic signed [3:0] P = 4'sd0
) (
    output logic [7:0] q_out
);
  localparam logic [7:0] Q = P;     // P is signed: sign-extended
  localparam logic signed [7:0] QS = P;
  if (Q != 8'hFE) $fatal(1, "Q must be 8'hFE");
  if (QS != 8'shFE) $fatal(1, "QS must be -2");
  assign q_out = Q;
endmodule

module const_convert_declared_type (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output logic [63:0] y,
    output logic [7:0] y_free
);
  // Truncation of an int.
  localparam int Y = 300;                         // 32'h0000012C
  localparam logic [7:0] X = Y;                   // 8'h2C
  localparam int NEG = -300;                      // 32'hFFFFFED4
  localparam logic signed [7:0] T = NEG;          // 8'hD4 = -44
  // Extension follows the source: signed source sign-extends, unsigned zero-extends,
  // whatever the target's signedness.
  localparam logic signed [3:0] S = -2;           // 4'hE
  localparam logic [7:0] SU = S;                  // 8'hFE
  localparam logic signed [7:0] SS = S;           // 8'hFE = -2
  localparam int WI = S;                          // -2
  localparam logic [3:0] U = 4'hE;
  localparam logic [7:0] UU = U;                  // 8'h0E
  localparam logic signed [7:0] US = U;           // 8'h0E = 14, not sign-extended
  // Enums: the base type's signedness decides the extension.
  typedef enum logic [3:0] {E_A = 4'd1, E_B = 4'd9} e4_t;
  typedef enum logic signed [3:0] {N_A = -4'sd1, N_B = 4'sd2} es_t;
  localparam e4_t EX = E_B;                       // 4'h9
  localparam int IE = E_B;                        // 9
  localparam logic [7:0] LE = E_B;                // 8'h09
  localparam es_t ES = N_A;                       // 4'hF
  localparam logic [7:0] LS = N_A;                // 8'hFF
  localparam int IS = ES;                         // -1
  // Struct members, named and positional patterns.
  typedef struct {
    int unsigned N;
    logic [7:0] B;
    logic signed [7:0] SB;
  } s_t;
  localparam int KN = -1;
  localparam s_t D = '{N: KN, B: Y, SB: KN};      // N 32'hFFFFFFFF, B 8'h2C, SB 8'hFF
  localparam s_t D2 = '{KN, Y, S};                // N 32'hFFFFFFFF, B 8'h2C, SB 8'hFE
  // Package constants.
  localparam logic [7:0] XP = cvt_pkg::PI;        // 8'h2C
  localparam logic signed [11:0] XQ = cvt_pkg::PS; // 12'hFFE
  // Parameter default.
  parameter logic [7:0] PD = Y;                   // 8'h2C
  parameter logic [15:0] PE = S;                  // 16'hFFFE
  localparam cvt_pkg::e4_t PKE = cvt_pkg::EB;     // 4'h9
  localparam int PKI = cvt_pkg::EB;               // 9

  if (X != 8'h2C) $fatal(1, "X must be 8'h2C");
  if ($bits(X) != 8) $fatal(1, "X must be 8 bits");
  if (T != -8'sd44) $fatal(1, "T must be -44");
  if (SU != 8'hFE) $fatal(1, "SU must be 8'hFE");
  if (SS != -8'sd2) $fatal(1, "SS must be -2");
  if (WI != -2) $fatal(1, "WI must be -2");
  if (UU != 8'h0E) $fatal(1, "UU must be 8'h0E");
  if (US != 8'sd14) $fatal(1, "US must be 14");
  if (EX != E_B) $fatal(1, "EX must be E_B");
  if (IE != 9) $fatal(1, "IE must be 9");
  if (LE != 8'h09) $fatal(1, "LE must be 8'h09");
  if (ES != N_A) $fatal(1, "ES must be N_A");
  if (LS != 8'hFF) $fatal(1, "LS must be 8'hFF");
  if (IS != -1) $fatal(1, "IS must be -1");
  if (D.N != 32'hFFFF_FFFF) $fatal(1, "D.N must be 32'hFFFFFFFF");
  if (D.B != 8'h2C) $fatal(1, "D.B must be 8'h2C");
  if (D.SB != 8'hFF) $fatal(1, "D.SB must be 8'hFF");
  if (D2.N != 32'hFFFF_FFFF) $fatal(1, "D2.N must be 32'hFFFFFFFF");
  if (D2.B != 8'h2C) $fatal(1, "D2.B must be 8'h2C");
  if (D2.SB != 8'hFE) $fatal(1, "D2.SB must be 8'hFE");
  if (XP != 8'h2C) $fatal(1, "XP must be 8'h2C");
  if (XQ != 12'hFFE) $fatal(1, "XQ must be 12'hFFE");
  if (cvt_pkg::PT != 8'h2C) $fatal(1, "cvt_pkg::PT must be 8'h2C");
  if (cvt_pkg::PX != 8'hFE) $fatal(1, "cvt_pkg::PX must be 8'hFE");
  if (PD != 8'h2C) $fatal(1, "PD must be 8'h2C");
  if (PE != 16'hFFFE) $fatal(1, "PE must be 16'hFFFE");
  if (PKE != cvt_pkg::EB) $fatal(1, "PKE must be EB");
  if (PKI != 9) $fatal(1, "PKI must be 9");

  logic [7:0] q;
  cvt_sub #(.P(-4'sd2)) u_sub (.q_out(q));

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) y <= 64'd0;
    else y <= {X ^ a, T, SU, SS, UU, US, LE, LS} ^
              {D.N[7:0], D.B, D2.SB, XP, cvt_pkg::PX, PD, q, PE[7:0]} ^
              {28'd0, EX, 16'(IE), 16'(IS)} ;
  end

  always_ff @(posedge clk) y_free <= a ^ 8'(D2.N) ^ 8'(WI) ^ 8'(PKI) ^ 8'(PKE);
endmodule
