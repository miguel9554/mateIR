module flop_slices_scope_and_generate (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  en,
    input  wire [31:0] d,
    output reg  [23:0] q_rst,
    output reg  [23:0] q_nr
);
    // Reset flop: low byte from a module-scope block, upper bytes from a loop.
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_rst[7:0] <= 8'h81;
        else if (en[0]) q_rst[7:0] <= d[7:0];
    end
    genvar b;
    generate
        for (b = 1; b < 3; b = b + 1) begin : g_rst
            always @(posedge clk or negedge rst_n) begin
                if (!rst_n) q_rst[b*8 +: 8] <= 8'h10 * b + 8'h7;
                else if (en[b]) q_rst[b*8 +: 8] <= d[b*8 +: 8] ^ d[31:24];
            end
        end
    endgenerate

    // No reset: loop first, module-scope block writes the top byte.
    generate
        for (b = 0; b < 2; b = b + 1) begin : g_nr
            always @(posedge clk) begin
                if (en[b+1]) q_nr[b*8 +: 8] <= d[b*8 +: 8] + {7'h0, en[3]};
            end
        end
    endgenerate
    always @(posedge clk) begin
        q_nr[23:16] <= d[31:24];
    end
endmodule
