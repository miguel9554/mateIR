module packed_chain_select_untyped_static_fail (
    input wire [7:0] in,
    output wire o
);
    assign o = {in[3:0], in[7:4]}[5];
endmodule
