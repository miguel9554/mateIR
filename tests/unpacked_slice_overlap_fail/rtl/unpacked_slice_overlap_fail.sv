module unpacked_slice_overlap_fail (input logic [7:0] d, output logic [7:0] o);
    logic [7:0] mem [4];
    logic [7:0] cp [2];
    assign cp[0] = d, cp[1] = ~d;
    assign mem[1:2] = cp;
    assign mem[2] = d;
    assign mem[0] = d, mem[3] = d;
    assign o = mem[1] ^ mem[2];
endmodule
