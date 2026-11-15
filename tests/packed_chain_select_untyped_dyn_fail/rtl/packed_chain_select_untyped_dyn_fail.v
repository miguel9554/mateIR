module packed_chain_select_untyped_dyn_fail (
    input wire [7:0] in,
    input wire [2:0] k,
    output wire o
);
    assign o = {in[3:0], in[7:4]}[k];
endmodule
