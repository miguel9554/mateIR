module reversed_select_port_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    logic [0:7] u;
    assign u[4:7] = d[7:4];
    reversed_select_child child(.d(d[3:0]), .o(u[3:0]));
    assign result = u;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule

module reversed_select_child(input logic [3:0] d, output logic [3:0] o);
    assign o = d;
endmodule
