package pos_pkg;
    typedef struct packed {logic [3:0] a; logic [3:0] b;} pair_t;
    typedef struct packed {logic [3:0] c; logic [3:0] d;} other_t;
endpackage

module pos_child import pos_pkg::*; #(parameter pair_t P = '{a: 4'h1, b: 4'h2}) (output logic [7:0] y);
    assign y = P;
endmodule

module param_override_struct_mismatch import pos_pkg::*; (input logic clk, rst_n, input logic [7:0] d, output logic [7:0] q, q_plain);
    localparam other_t OV = '{c: 4'h3, d: 4'h4};
    logic [7:0] w;
    pos_child #(.P(OV)) i_c (.y(w));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 8'd0;
        else q <= w ^ d;
    always_ff @(posedge clk) q_plain <= w ^ d;
endmodule
