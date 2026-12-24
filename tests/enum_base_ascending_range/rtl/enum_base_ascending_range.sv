module enum_base_ascending_range(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    /* verilator lint_off ASCRANGE */
    typedef enum logic [0:2] {A, B, C} e_t;
    /* verilator lint_on ASCRANGE */
    e_t e;
    assign e = e_t'(d[2:0]);
    logic [7:0] result;
    assign result = {5'b0, e};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
