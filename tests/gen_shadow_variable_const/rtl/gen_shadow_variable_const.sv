module gen_shadow_variable_const #(
    parameter logic [31:0] s = 0
) (
    input logic clk, rst_n, d,
    output logic [31:0] q,
    output logic q_plain
);
    if (1) begin : g
        logic [3:0] s;
        localparam int K = $bits(s);
        assign s = {4{d}};
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= '0;
            else q <= 32'(s[0]) ^ K;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
