module reversed_select_unpacked_read_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    logic [3:0] a [0:3];
    assign a[0] = d[3:0];
    assign a[1] = d[7:4];
    assign a[2] = d[3:0];
    assign a[3] = d[7:4];
    assign result = 8'(a[1:0]);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
