module reversed_select_constant_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    localparam logic [0:7] A = 8'hca;
    localparam logic [3:0] B = A[3:0];
    assign result = d ^ {4'b0, B};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
