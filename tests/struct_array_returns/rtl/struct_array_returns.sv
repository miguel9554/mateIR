module struct_array_returns(
    input logic clk, rst_n,
    input logic [15:0] d,
    output logic [31:0] q, q_plain
);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    typedef word_t pair_t [0:1];
    function automatic pair_t f(input logic [15:0] x);
        pair_t tmp;
        tmp[0] = word_t'(x[15:8]);
        tmp[1] = word_t'(x[7:0]);
        f = tmp;
    endfunction
    function automatic word_t [1:0] packed_f(input logic [15:0] x);
        packed_f = 16'h1234;
        packed_f[1] = word_t'(x[15:8]);
        packed_f[0].tag = x[7:4];
        packed_f[0].data[2:1] = x[3:2];
    endfunction
    pair_t words;
    assign words = f(d);
    wire [31:0] result = {words[0], words[1], packed_f(d)};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
