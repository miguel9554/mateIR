module union_signed_member(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    typedef union packed {
        logic [7:0] raw;
        logic signed [7:0] value;
    } byte_view_t;
    byte_view_t u;
    assign u.raw = d;

    // Exercise implicit extension from the signed view and the unsigned view.
    /* verilator lint_off WIDTHEXPAND */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= u.value;
    always_ff @(posedge clk) q_plain <= u.raw;
    /* verilator lint_on WIDTHEXPAND */
endmodule
