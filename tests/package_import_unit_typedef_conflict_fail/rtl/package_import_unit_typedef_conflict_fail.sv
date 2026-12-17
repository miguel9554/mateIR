package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef enum logic {S0, S1} k_t;
    typedef logic [3:0] T;
endpackage

package b;
    localparam int W = 2;
    typedef logic [1:0] T;
endpackage

import a::*;
typedef T U;
import b::T;

module package_import_unit_typedef_conflict_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    U value;
    assign value = d[3:0];
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= 8'(value) + 8'($bits(value));
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
