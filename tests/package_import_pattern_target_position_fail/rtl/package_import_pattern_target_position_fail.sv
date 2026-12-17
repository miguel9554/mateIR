package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef struct packed {logic [7:0] x;} T;
    function automatic logic [7:0] g(input logic [7:0] v);
        return v ^ Mask;
    endfunction
endpackage

package b;
    localparam int W = 2;
    localparam logic [7:0] Mask = 8'h11;
    typedef struct packed {logic [3:0] y;} T;
endpackage

import a::*;

module package_import_pattern_target_position_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    a::T v;
    assign v = T'{d};
    import b::*;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= v.x;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
