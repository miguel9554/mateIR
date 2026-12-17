/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// #() overrides are evaluated in the parent at their self-determined type and converted to the
// child's declared type as an assignment; an untyped parameter takes the override value's type,
// and an untyped default its value's self type (IEEE 1800-2023 6.20.2, 23.10).
module param_override_types (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] u,
    output reg  [15:0] s8_o,      // signed [7:0] P = -2      -> 16'hFFFE
    output reg  [15:0] u8_o,      // [7:0] P = -2             -> 16'h00FE
    output reg  [15:0] u8sum_o,   // [7:0] P = 4'hF + 4'h1    -> 0 (self-determined, then 8 bits)
    output reg  [15:0] qbits_o,   // untyped Q = 4'hF         -> $bits 4
    output reg  [15:0] qy_o,      // Q + 0                    -> 15
    output reg  [15:0] qc_o,      // {Q + 4'h1}               -> 0
    output reg  [15:0] rbits_o,   // untyped R = -1           -> $bits 32
    output reg  [15:0] ry_o,      //                          -> 16'hFFFF
    output reg  [15:0] rneg_o,    // R < 0                    -> 16'hAAAA
    output reg  [15:0] zbits_o,   // localparam Z = 3 + 4     -> $bits 32
    output reg  [15:0] zgt_o,     // Z > -1                   -> 16'hAAAA
    output reg  [15:0] ubits_o,   // localparam U = 4'hF+4'h1 -> $bits 4
    output reg  [15:0] uc_o,      // {U + 4'h1}               -> 1
    output reg  [15:0] vbits_o,   // localparam V = 8'sd1     -> $bits 8
    output reg  [15:0] vy_o,      // -V                       -> 16'hFFFF
    output reg  [31:0] string_o   // string parameter widths  -> 32'h28081018
);
    wire [15:0] s8_w, u8_w, u8sum_w, qbits_w, qy_w, qc_w, rbits_w, ry_w, rneg_w;
    wire [15:0] zbits_w, zgt_w, ubits_w, uc_w, vbits_w, vy_w;

    pot_signed8     #(.P(-2))          i_s8    (.y(s8_w));
    pot_unsigned8   #(.P(-2))          i_u8    (.y(u8_w));
    pot_unsigned8   #(.P(4'hF + 4'h1)) i_u8sum (.y(u8sum_w));
    pot_untyped     #(.Q(4'hF))        i_q     (.bits(qbits_w), .y(qy_w), .c(qc_w));
    pot_untyped_lit #(.R(-1))          i_r     (.bits(rbits_w), .y(ry_w), .neg(rneg_w));
    pot_localparam                     i_lp    (.bits(zbits_w), .gt(zgt_w), .ub(ubits_w),
                                                .uc(uc_w), .vb(vbits_w), .vy(vy_w));

    wire [31:0] string_w;
    pot_string_params #(.P("HELLO")) i_string (.summary(string_w));

    // async reset flops
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            s8_o    <= 16'h0;
            u8_o    <= 16'h0;
            u8sum_o <= 16'h0;
            qbits_o <= 16'h0;
            qy_o    <= 16'h0;
            qc_o    <= 16'h0;
            rbits_o <= 16'h0;
            ry_o    <= 16'h0;
        end else begin
            s8_o    <= s8_w ^ u;
            u8_o    <= u8_w ^ u;
            u8sum_o <= u8sum_w ^ u;
            qbits_o <= qbits_w ^ u;
            qy_o    <= qy_w ^ u;
            qc_o    <= qc_w ^ u;
            rbits_o <= rbits_w ^ u;
            ry_o    <= ry_w ^ u;
        end
    end

    // flops without reset
    always @(posedge clk) begin
        rneg_o  <= rneg_w ^ u;
        zbits_o <= zbits_w ^ u;
        zgt_o   <= zgt_w ^ u;
        ubits_o <= ubits_w ^ u;
        uc_o    <= uc_w ^ u;
        vbits_o <= vbits_w ^ u;
        vy_o    <= vy_w ^ u;
        string_o <= string_w ^ {u, u};
    end
endmodule
