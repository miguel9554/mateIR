// External (black-box) register: its clock input is wired by the parent to the
// clock made by another external module.
module ext_reg (
    input  logic       clk_i,
    input  logic [7:0] d_i,
    output logic [7:0] q_o
);
    always_ff @(posedge clk_i) q_o <= d_i;
endmodule
