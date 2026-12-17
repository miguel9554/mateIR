package a;
    localparam int W = 4;
    localparam logic [7:0] Mask = 8'hA5;
    typedef enum logic {Disabled, Enabled} state_t;
endpackage

package p;
    import a::*;
endpackage

package consumer;
    import p::W;
endpackage

module package_import_nontransitive_fail (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [7:0] q, q_plain
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= '0;
        else q <= d;
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
