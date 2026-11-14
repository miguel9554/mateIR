// A parameter override takes a package constant: #(.W(p::K)).
package import_param_override_pkg_const_pass_p;
    localparam int K = 8;
endpackage

module import_param_override_pkg_const_pass_child #(
    parameter int W = 4
) (
    input  wire [W-1:0] i,
    output wire [W-1:0] o
);
    assign o = i + 1'b1;
endmodule

module import_param_override_pkg_const_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    import_param_override_pkg_const_pass_child #(
        .W(import_param_override_pkg_const_pass_p::K)
    ) u (
        .i(a),
        .o(y)
    );
endmodule
