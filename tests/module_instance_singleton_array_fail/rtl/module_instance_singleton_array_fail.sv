module module_instance_singleton_array_fail(
    input logic clk, rst_n,
    input logic d,
    output logic q, q_plain
);
    empty_child scalar (), u [0:0] ();

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule

module empty_child;
endmodule
