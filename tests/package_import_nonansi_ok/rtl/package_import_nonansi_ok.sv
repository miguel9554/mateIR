`define PACKAGE_IMPORT_LANE begin : lane assign generated[W] = d[W]; end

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

module nonansi_without_unit(d, y);
    import b::*;
    input logic [W-1:0] d;
    output logic [7:0] y;
    assign y = 8'($bits(d)) + 8'(d);
endmodule

import a::*;
module nonansi_with_unit(d, y);
    import b::*;
    input logic [W-1:0] d;
    output logic [7:0] y;
    assign y = 8'($bits(d)) + 8'(d);
endmodule

module package_import_nonansi_ok (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] y_with_unit, y_without_unit;
    nonansi_with_unit with_unit(.d(d[1:0]), .y(y_with_unit));
    nonansi_without_unit without_unit(.d(d[3:2]), .y(y_without_unit));
    wire [7:0] generated;
    for (genvar W = 0; W < 8; W++) `PACKAGE_IMPORT_LANE

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= y_with_unit + y_without_unit;
    end
    always_ff @(posedge clk) q_plain <= generated;
endmodule

`undef PACKAGE_IMPORT_LANE
