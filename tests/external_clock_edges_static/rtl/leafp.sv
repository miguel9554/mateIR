module leafp (input logic clk, input logic rst_n, input logic d, output logic q);
    logic q_r;
    // One flop with async reset, one without.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_r <= 1'b0;
        else        q_r <= d;
    end
    always_ff @(posedge clk) q <= q_r ^ d;
endmodule
