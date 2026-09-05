// The black box's output is declared async. It reaches flops of exactly one
// clock domain, which is precisely the shape the old sink-based inference would
// have called synchronous -- silently, making every CDC check over it pass
// vacuously. The declaration is authoritative, so sampling it without a
// declared synchronizer must be an error.
module external_declared_async_fail (
    input  logic clk,
    input  logic rstn,
    output logic q
);

    logic bb_dout;

    ext_async_src u_bb (
        .clk (clk),
        .dout(bb_dout)
    );

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) q <= '0;
        else       q <= bb_dout;
    end

endmodule
