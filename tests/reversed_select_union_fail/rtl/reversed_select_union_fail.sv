module reversed_select_union_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    typedef union packed { logic [7:0] raw; logic [0:7] data; } word_t;
    word_t u;
    always_comb begin
        u.raw = d;
        u.data[3:0] = 4'd3;
    end
    assign result = u.raw;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
