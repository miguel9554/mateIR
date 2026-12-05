module poa_child #(parameter int A [4] = '{1, 2, 3, 4}) (output logic [7:0] y);
    assign y = A[0] + A[3];
endmodule

module param_override_array_shape_fail (input logic clk, output logic [7:0] y);
    localparam int B [3] = '{5, 6, 7};
    logic [7:0] w;
    poa_child #(.A(B)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
