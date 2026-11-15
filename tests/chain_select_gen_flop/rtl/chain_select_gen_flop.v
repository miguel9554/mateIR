// Chained selects on a generate-local combinational base, a generate-local flop and a module flop.
module chain_select_gen_flop (
    input wire clk,
    input wire rst_n,
    input wire [63:0] in,
    input wire [1:0] k,
    output reg [7:0] r_gcomb,   // gw[2:1][2]
    output reg [7:0] r_gflop,   // gf[3:2][3]
    output reg [3:0] r_gdyn,    // gf[k][3:0]
    output reg [7:0] r_flop,    // fl[2:1][1]
    output reg [7:0] r_free     // no async reset
);
    logic [3:0][7:0] fl;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) fl <= 32'd0;
        else fl <= in[63:32];
    end

    generate
        if (1) begin : g
            wire [3:0][7:0] gw = in[31:0];
            logic [3:0][7:0] gf;
            always_ff @(posedge clk or negedge rst_n) begin
                if (!rst_n) begin
                    gf <= 32'd0;
                    r_gcomb <= 8'd0;
                    r_gflop <= 8'd0;
                    r_gdyn <= 4'd0;
                end else begin
                    gf <= in[31:0] ^ in[63:32];
                    r_gcomb <= gw[2:1][2];
                    r_gflop <= gf[3:2][3];
                    r_gdyn <= gf[k][3:0];
                end
            end
            always_ff @(posedge clk) begin
                r_free <= fl[k] ^ gf[1:0][0];
            end
        end
    endgenerate

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) r_flop <= 8'd0;
        else r_flop <= fl[2:1][1];
    end
endmodule
