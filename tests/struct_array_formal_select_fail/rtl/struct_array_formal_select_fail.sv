module struct_array_formal_select_fail(input logic [31:0] d, output logic [7:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    function automatic logic [7:0] get_word(input word_t [3:0] a);
        return a[2];
    endfunction
    assign q = get_word(d);
endmodule
