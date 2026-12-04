// oc is declared sync to clk but is driven by a folded constant: a constant
// has no timing, so it satisfies any declared domain. q_r / q_n are ordinary
// registered outputs (with and without async reset).
module folded_const_declared_output (
    input  logic clk,
    input  logic rst_n,
    input  logic d,
    output logic q_r,
    output logic q_n,
    output logic oc
);
    logic k;
    assign k = 1'b1 & 1'b0;
    assign oc = k;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_r <= 1'b0;
        else        q_r <= d;
    end

    always_ff @(posedge clk) q_n <= ~d;
endmodule
