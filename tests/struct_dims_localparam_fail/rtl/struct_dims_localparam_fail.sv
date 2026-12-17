module struct_dims_localparam_fail(input logic clk, rst_n, d, output logic q, q_plain);
    localparam type T = struct packed { logic [7:0] data; } [1:0];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= d;
    always_ff @(posedge clk) q_plain <= d;
endmodule
