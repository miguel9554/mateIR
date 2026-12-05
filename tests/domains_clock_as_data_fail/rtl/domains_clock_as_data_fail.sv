// A clock may be connected to a clock port, but not consumed as data.
//
// flop_resolve already rejects a clock appearing by name in a cone it walks,
// but that walk stops at a black box's producer-less output, so it never sees
// the clock replicated into u_bb's data port here. Propagation used to demote
// the result to async without a word, which is exactly the shape that makes
// every downstream CDC check pass vacuously.
module domains_clock_as_data_fail (
    input  logic       clk,
    input  logic       rstn,
    output logic [7:0] q
);
    logic [7:0] bb_out;

    ext_sink u_bb (
        .clk  (clk),
        .wdata({8{clk}}),
        .rdata(bb_out)
    );

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) q <= '0;
        else       q <= bb_out;
    end
endmodule
