// Two submodule outputs drive overlapping slices.
module ps_fail_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = d;
endmodule

module output_port_select_overlap_fail (
    input  wire [7:0] in,
    output wire [7:0] out
);
    logic [7:0] v;
    ps_fail_child #(.W(4)) u0(.d(in[3:0]), .q(v[3:0]));
    ps_fail_child #(.W(2)) u1(.d(in[5:4]), .q(v[2:1]));
    assign out = in;
endmodule
