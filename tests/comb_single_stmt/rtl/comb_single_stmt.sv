// A single-statement always_comb / always @* body (no begin ... end) is a one-statement block.
module comb_single_stmt (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    logic [7:0] y1;
    logic [7:0] y2;
    logic [7:0] y3;

    always_comb y1 = a & b;
    always @* y2 = a | b;
    always_comb
        if (a[0]) y3 = a ^ b;
        else      y3 = a + b;

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 8'h00;
        else        q_1 <= y1;

    always_ff @(posedge clk) begin
        q_2 <= y2;
        q_3 <= y3;
    end
endmodule
