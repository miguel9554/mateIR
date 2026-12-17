// Illegal SV (nonblocking assignment to an automatic variable, 10.4.2).
module lifetime_nba_to_local_fail (input logic clk, input logic [7:0] a, output logic [7:0] q);
    always_ff @(posedge clk) begin
        automatic logic [7:0] q = a;
        q <= a + 8'd1;
    end
endmodule
