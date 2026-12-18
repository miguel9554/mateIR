module struct_type_param_port_dpi_fail #(
    parameter type T = struct packed { logic [7:0] data; }
) (
    input logic clk, rst_n,
    input T i,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= i.data;
    always_ff @(posedge clk) q_plain <= i.data;
endmodule
