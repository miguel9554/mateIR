module case_matches_fail (
    input wire clk,
    input wire rst_n,
    input logic d,
    output logic q
);
    always_ff @(posedge clk)
        case (d) matches
            1'b1: q <= 1'b1;
            default: q <= 1'b0;
        endcase
endmodule
