// v1 external modules carry packed scalar/vector ports only: an unpacked
// dimension would need per-leaf boundary handling in the DPI wrapper.
module ext_unpacked (
    input  logic       clk,
    output logic [7:0] dout [0:1]
);
endmodule
