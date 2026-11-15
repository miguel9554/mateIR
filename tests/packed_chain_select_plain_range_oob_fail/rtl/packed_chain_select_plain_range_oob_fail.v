module packed_chain_select_plain_range_oob_fail (
    input wire [7:0] in,
    output wire [5:0] o
);
    assign o = in[9:4];
endmodule
