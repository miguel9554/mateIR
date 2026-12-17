module comb_loop_alias_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] a, b;
    assign a = b;
    assign b = a;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= a ^ d;
    always_ff @(posedge clk) q_plain <= b;
endmodule
