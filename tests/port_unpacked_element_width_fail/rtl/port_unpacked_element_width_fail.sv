module puew_child (input logic [7:0] d, output logic [3:0] r [2]);
    assign r[0] = d[3:0];
    assign r[1] = d[7:4];
endmodule
module port_unpacked_element_width_fail (input logic [7:0] d, output logic [7:0] o);
    logic [7:0] mem [2][2];
    puew_child u (.d(d), .r(mem[1]));
    assign {mem[0][0], mem[0][1]} = {d, d};
    assign o = mem[1][0];
endmodule
