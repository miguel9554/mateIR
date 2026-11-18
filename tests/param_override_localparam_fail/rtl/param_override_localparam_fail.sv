module pol_child #(parameter int W = 4) (output logic [7:0] y);
    localparam int L = 3;
    assign y = W + L;
endmodule

module param_override_localparam_fail (input logic clk, output logic [7:0] y);
    logic [7:0] w;
    pol_child #(.L(5)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
