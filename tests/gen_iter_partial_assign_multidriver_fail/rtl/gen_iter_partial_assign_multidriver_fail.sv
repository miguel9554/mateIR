// Every for-generate iteration drives the same bits w[1:0]: overlapping writes.
module gen_iter_partial_assign_multidriver_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    logic [3:0] w;
    assign w[3:2] = a[3:2];
    for (genvar i = 0; i < 2; i = i + 1) begin : g
        assign w[1:0] = a[1:0] + i;
    end
    always_ff @(posedge clk) y <= w;
endmodule
