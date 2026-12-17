// A skipped assertion would silently drop a side effect that simulation executes: an increment in
// an immediate assertion's expression is an error.
module assert_side_effect_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    logic [7:0] x;
    always_comb begin
        x = d;
        assert (x++ == 8'd1) else $error("bad");
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= x;
    end
endmodule
