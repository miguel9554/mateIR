module zero_replication_standalone_fail (
    input  logic clk,
    output logic y
);
    logic [0:0] q;
    always_ff @(posedge clk) q <= 1'b1;
    // Zero replication outside any concatenation is illegal.
    assign y = {0{q}};
endmodule
