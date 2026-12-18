module anonymous_struct_identity_fail (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    struct { logic data; } left;
    struct { logic data; } right;
    assign right.data = d;
    assign left = right;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 1'b0;
        else q <= left.data;
    always_ff @(posedge clk) q_plain <= d;
endmodule
