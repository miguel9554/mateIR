module unnamed_struct_type_param_dims_fail #(
    parameter type T = struct packed { logic [7:0] value; } [3:0]
) (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
