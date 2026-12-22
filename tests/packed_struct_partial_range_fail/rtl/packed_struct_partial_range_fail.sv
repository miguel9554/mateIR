module packed_struct_partial_range_fail (
    input logic clk, rst_n,
    input logic [1:0] d,
    output logic [1:0] q, plain_q
);
    typedef struct packed { logic [1:0] tag, data; } word_t;
    word_t w;
    logic [1:0] readback;

    always_comb begin
        w.data = d;
        readback = w[3:2];
        w.tag = d;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= readback;

    always_ff @(posedge clk) plain_q <= w.data;
endmodule
