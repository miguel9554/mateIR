module struct_array_oob_range_fail(input logic [31:0] d, output logic [15:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    word_t [3:0] words;
    assign words = d;
    assign q = words[4:3];
endmodule
