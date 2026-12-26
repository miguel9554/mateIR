module nonansi_duplicate_body_fail(clk, rst_n, d, q, q_plain);
    input clk, rst_n, d;
    output wire q;
    output reg q_plain;
    wire q;
    wire q;
    logic r;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) r <= 1'b0;
        else r <= d;
    assign q = r;
    always_ff @(posedge clk) q_plain <= d;
endmodule
