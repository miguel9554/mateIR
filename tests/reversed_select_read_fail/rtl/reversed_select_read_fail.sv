module reversed_select_read_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    assign result = {4'b0, d[0:3]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
