package a_pkg;
    typedef struct packed {
        logic [7:0] data;
        logic       valid;
    } payload_t;
endpackage

package b_pkg;
    typedef struct packed {
        logic [7:0] data;
        logic       valid;
    } payload_t;
endpackage

module struct_package_port_typedef_mismatch_child (
    input  a_pkg::payload_t in_s,
    output logic [8:0] data
);
    assign data = in_s;
endmodule

module struct_package_port_typedef_mismatch (input logic clk, rst_n, input logic [8:0] d, output logic [8:0] q, q_plain);
    b_pkg::payload_t x;

    logic [8:0] data;
    assign x = d;

    struct_package_port_typedef_mismatch_child u_child(
        .in_s(x), .data(data)
    );

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 9'd0;
        else q <= data;
    always_ff @(posedge clk) q_plain <= data;
endmodule
