module cast_real_operand_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] u8,
    output reg  [7:0] y
);
    localparam int X = int'(2.5);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= 8'h0;
        else        y <= u8 + X;
    end
endmodule
