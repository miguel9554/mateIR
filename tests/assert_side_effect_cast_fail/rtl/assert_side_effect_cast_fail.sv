// $cast writes its destination and executes in simulation: a skipped assertion would drop it.
module assert_side_effect_cast_fail (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] q
);
    typedef enum logic [1:0] {A, B, C, D} e_t;
    e_t e;
    always_comb begin
        e = A;
        assert ($cast(e, d[1:0])) else $error("bad");
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'd0;
        else q <= {6'd0, e};
    end
endmodule
