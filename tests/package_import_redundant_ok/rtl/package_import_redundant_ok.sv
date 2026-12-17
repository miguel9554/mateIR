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
module first_case(input logic [7:0] d, output logic [7:0] y);
    localparam int X = W;
    import a::*;
    assign y = d ^ 8'(X);
endmodule

module second_case import a::*; (input logic [7:0] d, output logic [7:0] y);
    localparam int X = W;
    import a::W;
    assign y = d ^ 8'(X);
endmodule

module third_case(input logic [7:0] d, output logic [7:0] y);
    import a::*;
    localparam int X = W;
    import a::*, a::W;
    assign y = d ^ 8'(X);
endmodule

module fourth_case(input logic [7:0] d, output logic [7:0] y);
    import a::*;
    localparam int X = W;
    import b::*;
    assign y = d ^ 8'(X);
endmodule

module package_import_redundant_ok (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    logic [7:0] y1, y2, y3, y4;
    first_case c1(.d(d), .y(y1));
    second_case c2(.d(d), .y(y2));
    third_case c3(.d(d), .y(y3));
    fourth_case c4(.d(d), .y(y4));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= y1 + y2 + y3 + y4;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
