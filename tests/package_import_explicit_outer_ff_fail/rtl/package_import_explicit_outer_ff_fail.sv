package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef enum logic {S0, S1} k_t;
    typedef logic [3:0] T;
endpackage

import a::W;

module package_import_explicit_outer_ff_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= d ^ 8'(W);
    end
    localparam int W = 3;
    always_ff @(posedge clk) q_plain <= d;
endmodule
