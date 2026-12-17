module case_generate_bare_items (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [3:0] assign_out, comb_out
);
    localparam int P = 1;
    logic [3:0] from_assign, from_comb;

    case (P)
        0: always_ff @(posedge clk) from_assign <= d[3:0];
        default: assign from_assign = d[7:4];
    endcase

    case (P)
        0: always_ff @(posedge clk) from_comb <= d[7:4];
        default: always_comb from_comb = d[3:0];
    endcase

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) {assign_out, comb_out} <= '0;
        else {assign_out, comb_out} <= {from_assign, from_comb};
endmodule
