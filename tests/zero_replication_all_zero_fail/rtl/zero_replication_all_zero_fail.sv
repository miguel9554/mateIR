module zero_replication_all_zero_fail (
    input  logic       clk,
    input  logic       a,
    output logic [0:0] y
);
    logic q;
    always_ff @(posedge clk) q <= a;
    // The inner concatenation has only zero-size operands, so it is illegal.
    assign y = { {{0{q}}}, q };
endmodule
