module concat_seq_dup_fail (input logic clk, input logic [7:0] d, output logic [3:0] o);
    logic [3:0] v;
    always_ff @(posedge clk) {v[3:0], v[2]} <= d[4:0];
    assign o = v;
endmodule
