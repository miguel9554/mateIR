// Range-select on a packed array of structs is not supported (constant evaluation).
module struct_array_range_localparam_fail (input wire [15:0] in, output wire [15:0] out);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;
    localparam s_t [3:0] SA = 32'hA1B2C3D4;
    localparam logic [15:0] P = SA[2:1];
    assign out = in ^ P;
endmodule
