module const_literal_4state_fail (
    input  logic [3:0] a,
    output logic [3:0] y
);
    // 4'b10x1 must be rejected as a 4-state constant, not silently parsed as 4'b0010.
    always_comb begin
        if (4'b10x1 == a) y = 4'd1;
        else              y = 4'd2;
    end
endmodule
