module struct_array_return_select_fail(input logic [7:0] d, output logic [15:0] q);
    typedef struct packed {logic [3:0] tag, data;} word_t;
    function automatic word_t [1:0] get_words(input logic [7:0] a);
        get_words = 16'h1234;
        get_words[1] = a;
    endfunction
    assign q = get_words(d);
endmodule
