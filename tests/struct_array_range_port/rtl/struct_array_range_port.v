// Range-select on a packed array of structs (output-port target).
module sarp_child (input wire [15:0] d, output wire [15:0] q);
    assign q = ~d;
endmodule

module struct_array_range_port (input wire clk, input wire [31:0] in, output wire [31:0] out);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;
    s_t [3:0] sa;
    assign sa[0] = in[7:0];
    assign sa[3] = in[31:24];
    sarp_child u(.d(in[23:8]), .q(sa[2:1]));
    assign out = sa;
endmodule
