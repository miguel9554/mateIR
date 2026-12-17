module nonansi_sub (
    clk,
    rst_n,
    data_in,
    data_out
);

input wire clk;
input wire rst_n;
input wire [7:0] data_in;
output reg [7:0] data_out;

always @(posedge clk or negedge rst_n) begin
    if (!rst_n)
        data_out <= 8'h0;
    else
        data_out <= data_in + 8'h1;
end

endmodule
