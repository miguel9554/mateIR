// A side effect in the argument of a message task in an assertion branch is an error, too.
// `<=` in the condition is a comparison and is fine.
module assert_side_effect_args_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    logic [7:0] x;
    always_comb begin
        x = d;
        assert (x <= 8'd255) else $display("%d", x += 8'd1);
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= x;
    end
endmodule
