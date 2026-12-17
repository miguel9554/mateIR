module reversed_select_unpacked_write_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    logic [3:0] a [3:0];
    logic [3:0] b [1:0];
    assign b = '{d[7:4], d[3:0]};
    assign a[0:1] = b;
    assign result = {a[0], a[1]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
