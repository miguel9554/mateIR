module packed_chain_select_untyped_indexed_fail (
    input wire [7:0] in,
    input wire [2:0] k,
    output wire [1:0] o
);
    assign o = {in[3:0], in[7:4]}[k +: 2];
endmodule
