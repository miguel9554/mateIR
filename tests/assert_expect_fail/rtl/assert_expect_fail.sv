// `expect` blocks the process until a property holds: it is not an assertion and is not skipped.
module assert_expect_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else begin
            expect (@(posedge clk) 1'b1 ##1 1'b1) else $error("e");
            q <= d;
        end
    end
endmodule
