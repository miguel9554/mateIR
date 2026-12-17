// An always_comb target read before the block writes it: a simulator reads its previous value, so
// reading the end-of-block value would be a sim/synth mismatch.
module rba_comb_whole_before_write_fail (input logic [7:0] a, output logic [7:0] y);
    logic [7:0] t, u;
    always_comb begin
        u = t + 8'd1;        // reads t before it is assigned in this block
        t = a;
    end
    assign y = u;
endmodule
