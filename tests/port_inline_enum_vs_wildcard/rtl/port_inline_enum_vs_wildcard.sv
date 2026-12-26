// A port's inline enum members are module-scope declarations; a wildcard-imported name of the
// same name is hidden by them (IEEE 1800-2023 26.3). The enum port is on a child module
// because a top port cannot carry an inline enum through the DPI wrapper.
package port_inline_enum_vs_wildcard_p;
    localparam logic [7:0] E = 8'd77;
    localparam logic [7:0] F = 8'd5;
endpackage

module port_inline_enum_vs_wildcard_child (
    input  wire [7:0] a,
    output enum logic [1:0] {D, E} mode,
    output wire [7:0] y
);
    import port_inline_enum_vs_wildcard_p::*;
    assign mode = D;
    // E is the port enum's member (value 1), F is the package's constant.
    assign y = a + 8'(E) + F;
endmodule

module port_inline_enum_vs_wildcard (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y
);
    port_inline_enum_vs_wildcard_child u (
        .a(a),
        .mode(),
        .y(y)
    );
endmodule
