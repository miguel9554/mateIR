// Static out-of-bounds range select on an output port target.
module ps_fail_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = d;
endmodule

module output_port_select_oob_fail (
    input  wire [7:0] in,
    output wire [7:0] out
);
    logic [7:0] v;
    ps_fail_child #(.W(4)) u(.d(in[3:0]), .q(v[9:6]));
    assign out = in;
endmodule
