// Chained selects after an unpacked-array element select.
module chain_select_unpacked_elem (
    input wire clk,
    input wire rst_n,
    input wire [127:0] in,
    input wire [1:0] i,
    input wire [1:0] j_raw,
    output reg [7:0] r_rng,     // mem[i][3:2][2]  == mem[i][2]
    output reg [0:0] r_bit,     // mem[i][3:2][2][5]
    output reg [15:0] r_part,   // mem[i][j+:2]  (flat 16 bits)
    output reg [7:0] r_free     // no async reset
);
    logic [3:0][7:0] mem [4];
    // j in 0..2 so that j+:2 stays in range
    wire [1:0] j = (j_raw == 2'd3) ? 2'd0 : j_raw;

    always_comb begin
        mem[0] = in[31:0];
        mem[1] = in[63:32];
        mem[2] = in[95:64];
        mem[3] = in[127:96];
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rng <= 8'd0;
            r_bit <= 1'd0;
            r_part <= 16'd0;
        end else begin
            r_rng <= mem[i][3:2][2];
            r_bit <= mem[i][3:2][2][5];
            r_part <= mem[i][j+:2];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= mem[i][1:0][1] ^ mem[i][j+:2][15:8];
    end
endmodule
