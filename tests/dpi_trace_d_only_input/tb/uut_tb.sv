// Bounded TB for the DPI trace regression: `d` (a D-only input, see the RTL) changes
// at instants where nothing else happens -- between clock edges, several times per
// cycle, and twice within one instant -- so only the wrapper's trace-time input
// recording can make the DPI waveform follow it. Drives stimulus only.
module uut_tb(
    uut_if.master _if
);
    initial begin
        _if.clk = 1'b0;
        _if.d   = 8'h11;
        repeat (6) begin
            #2ns _if.d = _if.d + 8'd13;   // low phase, away from both edges
            #1ns _if.d = _if.d ^ 8'h5a;
            #2ns _if.clk = 1'b1;
            #1ns _if.d = _if.d + 8'd7;    // high phase
            #2ns _if.clk = 1'b0;
            #1ns begin _if.d = _if.d + 8'd1; _if.d = _if.d + 8'd2; end
        end
        // Final change with no edge after it: flushed when the model is destroyed.
        #2ns _if.d = 8'hc3;
        #3ns $finish;
    end
endmodule
