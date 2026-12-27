module gen_shadow_net_const (
    input logic clk, rst_n, d,
    output logic [31:0] q,
    output logic q_plain
);
    typedef logic [23:0] word_t;
    for (genvar i = 0; i < 1; i++) begin : outer
        if (i == 0) begin : inner
            wire [3:0] word_t;
            localparam int K = $bits(word_t);
            assign word_t = {4{d}};
            always_ff @(posedge clk or negedge rst_n)
                if (!rst_n) q <= '0;
                else q <= 32'(word_t[0]) ^ K;
        end
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
