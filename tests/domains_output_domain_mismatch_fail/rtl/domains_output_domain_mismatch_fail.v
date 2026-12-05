// The domains YAML declares 'q' async, but q is the output of a flop clocked
// by clk, so propagation derives sync-to-clk. A declaration the design
// contradicts is an error: the YAML is the interface spec, not a hint.
module domains_output_domain_mismatch_fail (
    input wire clk,
    input wire d,
    output reg q
);
    always @(posedge clk) begin
        q <= d;
    end
endmodule
