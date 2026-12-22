module struct_array_unassigned_range_fail(input logic [15:0] d, output logic [15:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    word_t [3:0] words;
    always_comb begin
        words[2].tag = d[7:4];
        q = words[2:1];
        words[2].data = d[3:0];
        words[1] = d[15:8];
    end
endmodule
