// A range select keeps its numbering, so [3] is outside v[2:1].
module ps_fail_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = d;
endmodule

module output_port_select_chain_oob_fail (
    input  wire [7:0] in,
    output wire [7:0] out
);
    logic [3:0][7:0] v;
    ps_fail_child #(.W(8)) u(.d(in), .q(v[2:1][3]));
    assign out = in;
endmodule
