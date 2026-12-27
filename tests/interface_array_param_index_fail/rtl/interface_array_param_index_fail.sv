interface iap_if #(parameter int W = 5);
    logic [7:0] d;
endinterface

module interface_array_param_index_fail(input logic clk, output int q);
    iap_if #(.W(9)) i [2] ();
    always_ff @(posedge clk) q <= i[2].W;
endmodule
