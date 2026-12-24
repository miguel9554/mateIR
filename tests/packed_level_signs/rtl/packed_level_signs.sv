module packed_level_signs(
    input logic clk, rst_n,
    input logic [31:0] d,
    output logic [7:0] q, q_plain
);
    typedef logic signed [7:0] s8;
    s8 [3:0] b;
    logic signed [3:0][7:0] a;
    logic [0:0] single;
    assign a = d;
    assign b = d;
    assign single = d[0:0];
    /* verilator lint_off UNSIGNED */
    wire [7:0] result = {a < 32'sd0, a[1] < 8'sd0, b < 32'sd0,
                         b[1] < 8'sd0, b[1][0] < 1'sb0, b[1:0] < 16'sd0,
                         $signed(b) < 32'sd0, single[0]};
    /* verilator lint_on UNSIGNED */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
