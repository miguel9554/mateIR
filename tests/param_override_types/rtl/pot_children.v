/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Children of param_override_types: each reports one parameter's value and width.
module pot_signed8 #(parameter signed [7:0] P = 8'sd0) (output wire [15:0] y);
    assign y = P;  // sign-extended: P is signed
endmodule

module pot_unsigned8 #(parameter [7:0] P = 8'd0) (output wire [15:0] y);
    assign y = P;  // zero-extended: P is unsigned
endmodule

// Untyped: takes the override value's type (IEEE 1800-2023 6.20.2).
module pot_untyped #(parameter Q = 1) (output wire [15:0] bits, output wire [15:0] y,
                                       output wire [15:0] c);
    assign bits = $bits(Q);
    assign y = Q + 0;
    assign c = {Q + 4'h1};  // self-determined at Q's width
endmodule

module pot_untyped_lit #(parameter R = 8'sd1) (output wire [15:0] bits, output wire [15:0] y,
                                               output wire [15:0] neg);
    assign bits = $bits(R);
    assign y = R;
    assign neg = (R < 0) ? 16'hAAAA : 16'h5555;
endmodule

module pot_localparam (output wire [15:0] bits, output wire [15:0] gt, output wire [15:0] ub,
                       output wire [15:0] uc, output wire [15:0] vb, output wire [15:0] vy);
    localparam Z = 3 + 4;
    localparam U = 4'hF + 4'h1;
    localparam V = 8'sd1;
    assign bits = $bits(Z);
    assign gt = (Z > -1) ? 16'hAAAA : 16'h5555;  // Z is int: signed compare
    assign ub = $bits(U);
    assign uc = {U + 4'h1};
    assign vb = $bits(V);
    assign vy = -V;
endmodule

module pot_string_params #(parameter P = "") (output wire [31:0] summary);
    localparam EMPTY = "";
    localparam ESCAPED = "A\n";
    localparam [23:0] TYPED = "B";

    assign summary = {8'($bits(P)), 8'($bits(EMPTY)), 8'($bits(ESCAPED)), 8'($bits(TYPED))};
endmodule
