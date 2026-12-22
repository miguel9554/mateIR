module unpacked_slice_oob_read_fail (input logic [7:0] d, output logic [7:0] o);
    logic [7:0] mem [4];
    logic [7:0] cp [2];
    assign mem[0] = d, mem[1] = d, mem[2] = d, mem[3] = d;
    assign cp = mem[3:4];
    assign o = cp[0] ^ cp[1];
endmodule
