package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef enum logic {S0, S1} k_t;
    typedef logic [3:0] T;
endpackage

import a::*;
module nonansi_body_type_child(clk, rst_n, d, q);
    localparam int W = 3;
    typedef logic [W-1:0] small_t;
    input logic clk, rst_n;
    input small_t d;
    output logic [7:0] q;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= 8'(d) + 8'($bits(d));
    end
endmodule

module package_import_nonansi_body_type_ok (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    nonansi_body_type_child child(.clk(clk), .rst_n(rst_n), .d(d[2:0]), .q(q));
    always_ff @(posedge clk) q_plain <= d;
endmodule
