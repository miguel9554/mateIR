// 'only_b1' is declared in sibling block b1 and must not be visible in b2.
module gen_sibling_leak_fail (
    input  logic       clk,
    input  logic [3:0] a,
    output logic [3:0] y
);
    logic [3:0] w;
    if (1) begin : b1
        logic [3:0] only_b1;
        assign only_b1 = a;
        assign w = only_b1;
    end
    logic [3:0] w2;
    if (1) begin : b2
        assign w2 = only_b1;
    end
    always_ff @(posedge clk) y <= w ^ w2;
endmodule
