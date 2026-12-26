package struct_port_scalar_assign_pkg;
    typedef struct packed {
        logic [7:0] data;
        logic       valid;
    } payload_t;
endpackage

module struct_port_scalar_assign (input logic clk, rst_n, input logic d, output logic [8:0] q, q_plain);
    wire scalar_input = d;
    logic [8:0] data;

    /* verilator lint_off WIDTHEXPAND */
    struct_port_scalar_assign_child u_child(
        .in_s(scalar_input), .data(data)
    );
    /* verilator lint_on WIDTHEXPAND */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 9'd0;
        else q <= data;
    always_ff @(posedge clk) q_plain <= data;
endmodule

module struct_port_scalar_assign_child (
    input struct_port_scalar_assign_pkg::payload_t in_s,
    output logic [8:0] data
);
    assign data = in_s;
endmodule
