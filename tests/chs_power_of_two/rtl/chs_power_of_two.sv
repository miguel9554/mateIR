/* verilator lint_off WIDTHEXPAND */
module chs_power_of_two (
    input logic clk, rst_n,
    input logic [7:0] a, output logic [63:0] y, z
);
    localparam int DATA_WIDTH = 32;
    wire signed [7:0] s = $signed(a);
    wire signed [7:0] signed_quotient = s / 8'sd4;
    wire signed [7:0] signed_remainder = s % 8'sd4;
    wire [11:0] wide_quotient = {4'b0, a} / (DATA_WIDTH / 8);
    wire [11:0] mixed_quotient = s / 12'd4;
    wire [11:0] wide_chain = (12'(a) + 12'd255) / 8'd8;
    wire [3:0] narrow_quotient = a / 8'd16;
    wire [7:0] unsigned_remainder = a % 8'd8;
    wire [63:0] result = {signed_quotient, signed_remainder, wide_quotient,
                          mixed_quotient, wide_chain, narrow_quotient, unsigned_remainder};
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) z <= result;
endmodule
