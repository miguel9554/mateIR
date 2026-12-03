// mate never sees an external module's body, so the clock domain of each of its
// ports is knowable only from a <module>.domains.yaml sidecar. Without one
// there is nothing to fall back on -- inferring a domain from the flops the
// output happens to reach would invent knowledge about the black box -- so a
// missing sidecar is a compile error.
module external_missing_domains_infer_fail (
    input  logic       clk,
    input  logic       rstn,
    input  logic [7:0] din,
    output logic [7:0] dout
);

    logic [7:0] bb_dout;

    ext_nodomains u_bb (
        .clk (clk),
        .din (din),
        .dout(bb_dout)
    );

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) dout <= '0;
        else       dout <= bb_dout;
    end

endmodule
