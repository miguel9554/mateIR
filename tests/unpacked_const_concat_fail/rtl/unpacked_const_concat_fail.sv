package unpacked_concat_consts;
    localparam logic [3:0] A [0:1] = '{4'h9, 4'h7};
endpackage

module unpacked_const_concat_fail (
    input logic clk,
    output logic [7:0] q
);
    always_ff @(posedge clk) q <= {unpacked_concat_consts::A};
endmodule
