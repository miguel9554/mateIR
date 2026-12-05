module packed_chain_select_multi_oob_fail (
    input wire [31:0] in,
    output wire [15:0] o
);
    wire [3:0][7:0] v = in;
    assign o = v[4:3];
endmodule
