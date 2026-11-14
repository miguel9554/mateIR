// Nested for-generates all continuously assign the same outer signal.
module gen_iter_nested_multidriver_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    logic [3:0] w;
    for (genvar i = 0; i < 2; i = i + 1) begin : go
        for (genvar j = 0; j < 2; j = j + 1) begin : gi
            assign w = a + i + j;
        end
    end
    always_ff @(posedge clk) y <= w;
endmodule
