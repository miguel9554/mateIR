module dpi_async_reset_same_pass (
    input  wire       clk,
    input  wire       rst,
    input  wire [7:0] d,
    output reg  [7:0] q,
    output reg  [7:0] qn = 8'h03,
    output wire [7:0] comb_o
);
    // q: flop with async reset (the same-pass scenarios A-C and the mid-cycle ones).
    always @(posedge clk or posedge rst) begin
        if (rst) q <= 8'h00;
        else     q <= d;
    end
    // qn: flop WITHOUT reset; must be unaffected by rst.
    always @(posedge clk) qn <= {qn[6:0], qn[7]} ^ q;
    assign comb_o = q ^ qn ^ d;
endmodule
