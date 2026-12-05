// Part-select of a packed struct variable is not supported.
module ps_fail_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = d;
endmodule

module output_port_select_struct_fail (
    input  wire [7:0] in,
    output wire [7:0] out
);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;
    s_t s;
    ps_fail_child #(.W(4)) u(.d(in[3:0]), .q(s[3:0]));
    assign out = in;
endmodule
