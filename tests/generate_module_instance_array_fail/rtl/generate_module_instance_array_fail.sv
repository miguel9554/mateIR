module generate_module_instance_array_fail #(parameter bit ENABLE = 1'b1)(
    input logic clk, rst_n,
    input logic d,
    output logic q, q_plain
);
    if (ENABLE) begin : g
        generated_empty_child u [2][0:0] ();
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule

module generated_empty_child;
endmodule
