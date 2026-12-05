// Output port select indices must be constant.
module ps_fail_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = d;
endmodule

module output_port_select_dynamic_fail (
    input  wire [7:0] in,
    output wire [7:0] out
);
    logic [7:0] v;
    logic [2:0] i;
    assign i = in[2:0];
    ps_fail_child #(.W(2)) u(.d(in[1:0]), .q(v[i+:2]));
    assign out = in;
endmodule
