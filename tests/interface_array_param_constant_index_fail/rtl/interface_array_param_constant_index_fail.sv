interface iapc_if #(parameter int W = 5);
    logic [7:0] d;
endinterface

module interface_array_param_constant_index_fail(input logic clk, output int q);
    iapc_if #(.W(9)) i [2] ();
    always_ff @(posedge clk)
        for (int k = 0; k < i[2].W; k++) q <= k;
endmodule
