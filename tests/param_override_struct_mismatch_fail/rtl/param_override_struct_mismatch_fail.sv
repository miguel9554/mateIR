package pos_pkg;
    typedef struct packed {logic [3:0] a; logic [3:0] b;} pair_t;
    typedef struct packed {logic [3:0] c; logic [3:0] d;} other_t;
endpackage

module pos_child import pos_pkg::*; #(parameter pair_t P = '{a: 4'h1, b: 4'h2}) (output logic [7:0] y);
    assign y = P;
endmodule

module param_override_struct_mismatch_fail import pos_pkg::*; (input logic clk, output logic [7:0] y);
    localparam other_t OV = '{c: 4'h3, d: 4'h4};
    logic [7:0] w;
    pos_child #(.P(OV)) i_c (.y(w));
    always_ff @(posedge clk) y <= w;
endmodule
