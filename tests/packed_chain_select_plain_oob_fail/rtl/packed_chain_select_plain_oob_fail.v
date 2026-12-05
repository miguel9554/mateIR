module packed_chain_select_plain_oob_fail (
    input wire [7:0] x,
    output wire o
);
    assign o = x[7:4][5];
endmodule
