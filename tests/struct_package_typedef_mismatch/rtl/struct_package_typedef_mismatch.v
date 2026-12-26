package a_pkg;
    typedef struct packed {
        logic [3:0] x;
        logic       y;
    } payload_t;
endpackage

package b_pkg;
    typedef struct packed {
        logic [3:0] x;
        logic       y;
    } payload_t;
endpackage

module struct_package_typedef_mismatch (input logic clk, rst_n, input logic [4:0] d, output logic [4:0] q, q_plain);
    a_pkg::payload_t a;
    b_pkg::payload_t b;

    assign b = d;

    always_comb begin
        a = b;
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 5'd0;
        else q <= a;
    always_ff @(posedge clk) q_plain <= a;
endmodule
