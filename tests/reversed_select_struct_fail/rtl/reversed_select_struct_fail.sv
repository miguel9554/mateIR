module reversed_select_struct_fail(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] result;
    typedef struct packed { logic [0:7] data; } word_t;
    word_t s;
    assign s.data = d;
    assign result = {4'b0, s.data[3:0]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
