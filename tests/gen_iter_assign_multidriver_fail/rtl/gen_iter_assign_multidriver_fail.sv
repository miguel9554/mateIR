// Every for-generate iteration continuously assigns the whole of w:
// multiple drivers.
module gen_iter_assign_multidriver_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    logic [3:0] w;
    for (genvar i = 0; i < 2; i = i + 1) begin : g
        assign w = a + i;
    end
    always_ff @(posedge clk) y <= w;
endmodule
