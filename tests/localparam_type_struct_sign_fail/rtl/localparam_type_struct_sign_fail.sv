module localparam_type_struct_sign_fail(input logic [7:0] d, output logic [7:0] q);
    localparam type T = struct packed signed { logic [7:0] data; };
    T value;
    assign value.data = d;
    assign q = value.data;
endmodule
