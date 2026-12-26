typedef struct packed { logic [3:0] hi; logic [3:0] lo; } s1_t;
typedef struct packed { logic [3:0] hi; logic [3:0] lo; } s2_t;

module const_convert_aggregate_mismatch (input logic clk, rst_n, input logic [7:0] a, output logic [7:0] q, q_plain);
  localparam s1_t D1 = '{hi: 4'd1, lo: 4'd2};
  localparam s2_t D2 = D1;


    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 8'd0;
        else q <= a ^ D2;
    always_ff @(posedge clk) q_plain <= a ^ D2;
endmodule
