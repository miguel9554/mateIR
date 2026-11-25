module domains_missing_source_fail (
    input wire clk,
    output reg q
);
    always @(posedge clk) begin
        q <= ~q;
    end
endmodule
