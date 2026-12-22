module struct_array_runtime_range_fail(input logic [31:0] d, input logic [1:0] i,
                                       output logic [15:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    word_t [3:0] words;
    assign words = d;
    assign q = words[i:1];
endmodule
