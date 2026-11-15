module packed_chain_select_plain_indexed_oob_fail (
    input wire [7:0] in,
    output wire [3:0] o
);
    assign o = in[6 +: 4];
endmodule
