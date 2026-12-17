module select_direction_legal(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    /* verilator lint_off ASCRANGE */
    logic [0:7] u;
    /* verilator lint_on ASCRANGE */
    logic [7:0] v;
    assign u = d;
    assign v = d;
    assign result = {u[3:3], v[3:3], u[0 +: 2], u[7 -: 2],
                     v[0 +: 1], d inside {[8'd16:8'd31]}};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
