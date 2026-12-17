module case_inside_wildcard_fail (
    input wire clk,
    input wire rst_n,
    input logic [3:0] d,
    output logic q
);
    always_ff @(posedge clk)
        case (d) inside
            4'b1??0: q <= 1'b1;
            default: q <= 1'b0;
        endcase
endmodule
