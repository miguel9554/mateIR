typedef struct packed {logic [3:0] a, b;} t_t;
module child(input logic [7:0] d, output t_t p);
    assign p = d;
endmodule

module type_d_implicit_output_name_sign_fail(input logic [7:0] d, output logic [7:0] q);
    // IEEE 1800-2023 23.3.2.3: the signal and the port must be equivalent.
    logic signed [7:0] p;
    child u(.p, .d(d));
    assign q = p;
endmodule
