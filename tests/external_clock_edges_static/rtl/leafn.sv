module leafn (input logic clk, input logic rst_n, input logic d, output logic q);
    logic q_r;
    always_ff @(negedge clk or negedge rst_n) begin
        if (!rst_n) q_r <= 1'b0;
        else        q_r <= d;
    end
    always_ff @(negedge clk) q <= q_r ^ d;
endmodule
