module unpacked_slice_oob_write_fail (input logic [7:0] d, output logic [7:0] o);
    logic [7:0] mem [4];
    logic [7:0] cp [2];
    assign cp[0] = d, cp[1] = ~d;
    assign mem[3+:2] = cp;
    assign o = mem[0];
endmodule
