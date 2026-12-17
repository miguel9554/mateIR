// An aggregate of one packed struct type cannot initialize a constant of another struct type.
typedef struct packed { logic [3:0] hi; logic [3:0] lo; } s1_t;
typedef struct packed { logic [3:0] hi; logic [3:0] lo; } s2_t;

module const_convert_aggregate_mismatch_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output logic [7:0] y
);
  localparam s1_t D1 = '{hi: 4'd1, lo: 4'd2};
  localparam s2_t D2 = D1;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) y <= 8'd0;
    else y <= a ^ D2;
  end
endmodule
