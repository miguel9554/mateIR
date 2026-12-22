module concat_target_dup_bit_fail (input logic [7:0] d, output logic [3:0] o);
    logic [3:0] v;
    assign {v[3:0], v[2]} = d[4:0];
    assign o = v;
endmodule
