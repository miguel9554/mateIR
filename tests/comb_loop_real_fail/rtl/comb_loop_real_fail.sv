module comb_loop_real_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    logic [15:0] o;
    assign o = o ^ {d, d};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;
    always_ff @(posedge clk) q_plain <= o;
endmodule
