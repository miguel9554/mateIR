module external_unpacked_port_fail (
    input  logic       clk,
    input  logic       rstn,
    output logic [7:0] dout
);

    logic [7:0] bb_dout [0:1];

    ext_unpacked u_bb (
        .clk (clk),
        .dout(bb_dout)
    );

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) dout <= '0;
        else       dout <= bb_dout[0];
    end

endmodule
