module struct_array_return_select(
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [15:0] q, q_plain
);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    function automatic word_t [1:0] get_words(input logic [7:0] a);
        get_words = 16'h1234;
        get_words[1] = a;
    endfunction

    wire [15:0] result = get_words(d);
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
