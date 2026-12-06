// D-only input: `d` reaches only flop D (through the internal wire `dn`) and no
// output combinationally, so the DPI wrapper has no comb cone for it. The TB changes
// `d` mid-cycle, away from both clock edges; with +MATE_DPI_TRACE the DPI waveform
// must still show `d` and `dn` changing at that instant (dpi-vcd-compare).
module dpi_trace_d_only_input (
    input  wire       clk,
    input  wire [7:0] d,
    output reg  [7:0] q
);
    wire [7:0] dn = d ^ 8'hff;
    always @(posedge clk) q <= dn;
endmodule
