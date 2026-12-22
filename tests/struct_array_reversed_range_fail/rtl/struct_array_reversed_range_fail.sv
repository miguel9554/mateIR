module struct_array_reversed_range_fail(input logic [31:0] d, output logic [15:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    word_t [4:7] words;
    assign words = d;
    assign q = words[6:5];
endmodule
