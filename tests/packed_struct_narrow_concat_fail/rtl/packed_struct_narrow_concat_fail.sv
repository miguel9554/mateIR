package narrow_concat_consts;
    typedef struct packed {
        logic [1:0] tag;
        logic [1:0] data;
    } word_t;
    localparam word_t A = '{tag: 2'b10, data: 2'b01};
endpackage

module packed_struct_narrow_concat_fail(input logic clk, output logic [3:0] q);
    narrow_concat_consts::word_t [1:0] words;

    assign words = {narrow_concat_consts::A};
    always_ff @(posedge clk) q <= {words[1].tag, words[0].data};
endmodule
