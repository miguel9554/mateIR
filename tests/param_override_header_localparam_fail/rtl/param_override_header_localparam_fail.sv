module pohl_child #(parameter int W = 4, localparam int L = 3) (output logic [7:0] y);
    assign y = W + L;
endmodule

module param_override_header_localparam_fail (input logic clk, output logic [7:0] y);
    logic [7:0] w;
    pohl_child #(.L(5)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
