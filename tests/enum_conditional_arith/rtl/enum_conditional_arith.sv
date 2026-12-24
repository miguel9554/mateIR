module enum_conditional_arith(
    input logic clk, rst_n, c,
    output logic [2:0] q, q_plain
);
    typedef enum logic [1:0] {E_A, E_B} e_t;
    /* verilator lint_off WIDTHEXPAND */
    wire [2:0] result = {(c ? E_A : E_B) + 2'd1};
    /* verilator lint_on WIDTHEXPAND */

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
