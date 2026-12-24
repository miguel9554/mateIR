module constant_single_bit_array_conversion(
    input logic clk, rst_n,
    output logic [7:0] q, q_plain
);
    localparam logic SCALARS [0:1] = '{1'b1, 1'b0};
    localparam logic [0:0] VECTORS [0:1] = '{1'b0, 1'b1};
    localparam logic [0:0] TO_VECTOR [0:1] = SCALARS;
    localparam logic TO_SCALAR [0:1] = VECTORS;

    function automatic logic vector_element(input logic [0:0] x [0:1]);
        return x[0][0];
    endfunction
    function automatic logic scalar_element(input logic x [0:1]);
        return x[1];
    endfunction
    localparam logic V = vector_element(SCALARS);
    localparam logic S = scalar_element(VECTORS);
    wire [1:0] overrides;
    constant_single_bit_array_child #(.SCALARS(VECTORS), .VECTORS(SCALARS))
        u_child (.o(overrides));
    wire [7:0] result = {TO_VECTOR[0][0], TO_VECTOR[1][0],
                         TO_SCALAR[0], TO_SCALAR[1], V, S, overrides};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule

module constant_single_bit_array_child #(
    parameter logic SCALARS [0:1] = '{1'b0, 1'b0},
    parameter logic [0:0] VECTORS [0:1] = '{1'b0, 1'b0}
)(output logic [1:0] o);
    assign o = {SCALARS[1], VECTORS[0][0]};
endmodule
