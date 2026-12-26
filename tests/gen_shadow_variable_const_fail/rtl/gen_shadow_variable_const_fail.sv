module gen_shadow_variable_const_fail #(
    parameter logic [31:0] s = 0
) (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    if (1) begin : g
        logic [3:0] s;
        localparam int K = $bits(s);
        assign s = {4{d}};
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= 1'b0;
            else q <= s[0] ^ 1'(K);
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
