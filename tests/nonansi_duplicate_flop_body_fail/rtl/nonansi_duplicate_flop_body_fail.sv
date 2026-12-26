module nonansi_duplicate_flop_body_fail(clk, rst_n, d, q, q_plain);
    input clk, rst_n, d;
    output q;
    output reg q_plain;
    reg q;
    wire q;
    if (1) begin : g
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= 1'b0;
            else q <= d;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
