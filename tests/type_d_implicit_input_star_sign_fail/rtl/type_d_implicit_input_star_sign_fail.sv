typedef struct packed {logic [3:0] a, b;} t_t;
module child(input t_t p, output logic [7:0] q);
    assign q = p;
endmodule

module type_d_implicit_input_star_sign_fail(input logic [7:0] d, output logic [7:0] q);
    // IEEE 1800-2023 23.3.2.4: the signal and the port must be equivalent.
    logic signed [7:0] p;
    child u(.*, .q(q));
    assign p = d;
endmodule
