// Enum members used inside constant contexts: localparam arithmetic, static
// bit/part selects, generate conditions, generate-loop bounds, and package enums.
module enum_const_context (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output logic [7:0] y,
    output logic [3:0] y_free
);
  typedef enum int {E_A = 0, E_B = 1, E_C = 2} loc_e;

  localparam int X = E_C + 1;               // 3
  localparam int W = enum_const_pkg::P_C + 1; // 3
  localparam logic [3:0] LP = X + E_B;      // 4

  logic [3:0] m;
  logic [3:0] g;
  wire  [1:0] h;

  always_comb begin
    m = '0;
    m[E_B]                 = a[E_C];
    m[enum_const_pkg::P_C] = a[enum_const_pkg::P_B];
    m[X:W]                 = {1'b0} ^ a[X +: 1];
  end

  generate
    if (E_C == 2) begin : g_if
      assign g = a[3:0] ^ LP;
    end else begin : g_else
      assign g = a[3:0];
    end
    for (genvar i = E_A; i < E_B + 1; i++) begin : g_loop
      assign h[i] = a[4 + i];
    end
  endgenerate

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) y <= 8'd0;
    else        y <= {g, m} ^ {2'b00, h, 4'd0};
  end

  always_ff @(posedge clk) y_free <= m ^ g;
endmodule
