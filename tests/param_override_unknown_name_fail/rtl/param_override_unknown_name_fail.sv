module pun_child #(parameter int W = 4) (output logic [7:0] y);
    assign y = W;
endmodule

module param_override_unknown_name_fail (input logic clk, output logic [7:0] y);
    logic [7:0] w;
    pun_child #(.NOPE(5)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
