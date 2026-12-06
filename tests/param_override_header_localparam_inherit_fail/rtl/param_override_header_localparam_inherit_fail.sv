// `B` has no keyword, so it inherits localparam from `A` and is not overridable.
module pohli_child #(parameter int D = 4, localparam int A = $clog2(D), int B = A + 1) (output logic [7:0] y);
    assign y = D + A + B;
endmodule

module param_override_header_localparam_inherit_fail (input logic clk, output logic [7:0] y);
    logic [7:0] w;
    pohli_child #(.D(4), .B(4)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
