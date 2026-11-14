// A module-level signal driven from inside a for-generate iteration and again
// outside it: multiple drivers.
module gen_multi_driver_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    logic [3:0] w;
    for (genvar i = 0; i < 4; i = i + 1) begin : g
        assign w[i] = a[i];
    end
    assign w[1] = ~a[1];
    always_ff @(posedge clk) y <= w;
endmodule
