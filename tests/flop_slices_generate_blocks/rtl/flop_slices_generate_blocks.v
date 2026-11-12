module flop_slices_generate_blocks (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  en,
    input  wire [31:0] d,
    output reg  [31:0] q_rst,
    output reg  [31:0] q_nr,
    output reg  [31:0] o_q2,
    output reg  [31:0] o_q3
);
    reg [15:0] q2 [0:1];
    reg [15:0] q3 [0:1];

    // Flat loop, async reset (ibex form).
    genvar b;
    generate
        for (b = 0; b < 4; b = b + 1) begin : g
            always @(posedge clk or negedge rst_n) begin
                if (!rst_n) q_rst[b*8+:8] <= b * 8'h11 + 8'h05;
                else if (en[b]) q_rst[b*8+:8] <= d[b*8+:8];
            end
        end
    endgenerate

    // Flat loop, no reset.
    generate
        for (b = 0; b < 4; b = b + 1) begin : gn
            always @(posedge clk) begin
                if (en[b]) q_nr[b*8+:8] <= ~d[b*8+:8];
            end
        end
    endgenerate

    // Nested loops, async reset.
    genvar i, j;
    generate
        for (i = 0; i < 2; i = i + 1) begin : gi
            for (j = 0; j < 2; j = j + 1) begin : gj
                always @(posedge clk or negedge rst_n) begin
                    if (!rst_n) q2[i][j*8+:8] <= i * 8'h30 + j * 8'h07 + 8'h01;
                    else if (en[i*2+j]) q2[i][j*8+:8] <= d[(i*2+j)*8+:8] + 8'h01;
                end
            end
        end
    endgenerate

    // Nested loops, no reset.
    generate
        for (i = 0; i < 2; i = i + 1) begin : gk
            for (j = 0; j < 2; j = j + 1) begin : gl
                always @(posedge clk) begin
                    if (en[i*2+j]) q3[i][j*8+:8] <= d[(i*2+j)*8+:8] ^ 8'h5A;
                end
            end
        end
    endgenerate

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_q2 <= 32'h0;
            o_q3 <= 32'h0;
        end else begin
            o_q2 <= {q2[1], q2[0]};
            o_q3 <= {q3[0], q3[1]};
        end
    end
endmodule
