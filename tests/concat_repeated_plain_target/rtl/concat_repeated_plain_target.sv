module concat_repeated_plain_target (
    input logic clk, rst_n, input logic [31:0] d,
    output logic [7:0] q, plain_q
);
    logic unused_comb, unused_seq, unused_cont;
    logic [3:0] comb_value, seq_value, cont_value;
    always_comb {unused_comb, comb_value, unused_comb} = d[5:0];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) {unused_seq, seq_value} <= '0;
        else {unused_seq, seq_value, unused_seq} <= d[11:6];
    assign {unused_cont, cont_value, unused_cont} = d[17:12];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= {comb_value, seq_value};
    always_ff @(posedge clk) plain_q <= {cont_value, comb_value};
endmodule
