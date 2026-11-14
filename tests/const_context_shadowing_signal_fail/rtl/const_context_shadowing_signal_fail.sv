// A net declared in a generate block hides the module parameter of the same name inside that
// block; a net is not a constant, so it cannot size a declaration there.
module const_context_shadowing_signal_fail #(
    parameter int P = 4
) (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    if (1) begin : g
        logic [7:0] P;
        logic [P-1:0] z;
        assign P = a;
        assign z = a[3:0];
        assign y = {4'd0, z};
    end
endmodule
