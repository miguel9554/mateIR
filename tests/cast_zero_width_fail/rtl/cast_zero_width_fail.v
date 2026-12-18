module cast_zero_width_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] u8,
    output reg  [7:0] y
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= 8'h0;
        else        y <= (0)'(u8);
    end
endmodule
