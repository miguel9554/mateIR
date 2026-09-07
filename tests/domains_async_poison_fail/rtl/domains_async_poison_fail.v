// An asynchronous operand poisons everything derived from it: `sync_in &
// async_in` is asynchronous, not synchronous, so the flop sampling it needs a
// declared synchronizer. Were the async operand dropped during the merge, the
// result would look synchronous and this CDC check would pass vacuously.
module domains_async_poison_fail (
    input wire clk,
    input wire sync_in,
    input wire async_in,
    output reg q
);
    always @(posedge clk) begin
        q <= sync_in & async_in;
    end
endmodule
