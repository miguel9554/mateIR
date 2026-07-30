// Every port of an external module is part of the model boundary, so leaving
// one unconnected must be a compile error: an unconnected input port would
// otherwise leave its boundary sink undriven.
module external_unconnected_port_fail (
    input  logic       clk,
    input  logic       rstn,
    input  logic [7:0] din,
    output logic [7:0] dout
);

    logic [7:0] bb_dout;

    // `din` is deliberately left unconnected.
    ext_blackbox u_bb (
        .clk (clk),
        .dout(bb_dout)
    );

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) dout <= '0;
        else       dout <= bb_dout ^ din;
    end

endmodule
