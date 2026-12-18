/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Casts to the built-in integer types convert like an assignment (IEEE 1800-2023 6.24.1): the
// operand is evaluated at max(target width, own width) with its own sign, then truncated; the
// result takes the type's sign. Checked in constants (generate $fatal against hand-derived
// values) and in hardware.
package cast_builtin_pkg;
    typedef struct packed { logic [int'(4'sd3)-1:0] f; logic [1:0] g; } s_t;
    localparam s_t K = s_t'(int'(5'sd9));            // 9 = 5'b01001: f = 3'b010, g = 2'b01
    localparam int PW = int'(3'd5);
endpackage

module cast_builtin_types (
    input  wire              clk,
    input  wire              rst_n,
    input  wire        [7:0] u8,
    input  wire        [7:0] v8,
    input  wire signed [7:0] s8,
    input  wire        [3:0] u4,
    input  wire signed [3:0] s4,
    output reg [1:0] o_b23,
    output reg signed [31:0] o_ints,
    output reg signed [31:0] o_intu,
    output reg signed [31:0] o_carry,
    output reg signed [15:0] o_sh,
    output reg o_log,
    output reg o_bit8,
    output reg o_negu,
    output reg o_negs,
    output reg signed [31:0] o_fill,
    output reg signed [31:0] o_bits,
    output reg signed [7:0] o_byte,
    output reg signed [63:0] o_long,
    output reg signed [31:0] o_integer,
    output reg o_reg,
    output reg [4:0] o_k,
    output reg o_idx,
    output reg [1:0] o_gen,
    output reg signed [31:0] o_cs,
    output reg signed [31:0] o_cbits
);
    localparam int C_BIT2   = bit'(2);                       // 2 truncated to one bit: 0
    localparam int C_BIT3   = bit'(3);                       // 1
    localparam int C_INTS   = int'(4'sb1000);                // signed narrow operand: -8
    localparam int C_INTU   = int'(4'b1000);                 // unsigned narrow operand: 8
    localparam int C_SH     = shortint'(32'h1_8001);         // low 16 bits, signed: -32767
    localparam int C_CARRY  = int'(8'd200 + 8'd100);         // carry kept: 300
    localparam int C_LOG    = logic'(8'd3 > 8'd2);           // 1
    localparam int C_NEGU   = (int'(4'b1111) < 0) ? 1 : 0;   // 15: not negative
    localparam int C_NEGS   = (int'(4'sb1111) < 0) ? 1 : 0;  // -1: negative
    localparam int C_FILL   = int'('1);                      // '1 fills the cast: -1
    localparam int C_BITS   = $bits(int'(4'd1));             // 32
    localparam int C_BYTE   = byte'(9'h1FF);                 // 8'hFF signed: -1
    localparam int C_LONG   = longint'(-5);                  // -5
    localparam int C_INTGR  = integer'(16'sh8000);           // -32768
    localparam int C_REG    = reg'(3);                       // 1
    localparam int C_PKG    = cast_builtin_pkg::PW;          // 5
    localparam logic [4:0] C_K = cast_builtin_pkg::K;        // 5'b01001

    if (C_BIT2 != 0)        begin : g_chk_bit2   $fatal(1, "bit'(2) != 0");        end
    if (C_BIT3 != 1)        begin : g_chk_bit3   $fatal(1, "bit'(3) != 1");        end
    if (C_INTS != -8)       begin : g_chk_ints   $fatal(1, "int'(4'sb1000)");      end
    if (C_INTU != 8)        begin : g_chk_intu   $fatal(1, "int'(4'b1000)");       end
    if (C_SH != -32767)     begin : g_chk_sh     $fatal(1, "shortint'");           end
    if (C_CARRY != 300)     begin : g_chk_carry  $fatal(1, "int'(a + b) carry");   end
    if (C_LOG != 1)         begin : g_chk_log    $fatal(1, "logic'(a > b)");       end
    if (C_NEGU != 0)        begin : g_chk_negu   $fatal(1, "int'(4'b1111) < 0");   end
    if (C_NEGS != 1)        begin : g_chk_negs   $fatal(1, "int'(4'sb1111) < 0");  end
    if (C_FILL != -1)       begin : g_chk_fill   $fatal(1, "int'('1)");            end
    if (C_BITS != 32)       begin : g_chk_bits   $fatal(1, "$bits(int'(x))");     end
    if (C_BYTE != -1)       begin : g_chk_byte   $fatal(1, "byte'");               end
    if (C_LONG != -5)       begin : g_chk_long   $fatal(1, "longint'");            end
    if (C_INTGR != -32768)  begin : g_chk_intgr  $fatal(1, "integer'");            end
    if (C_REG != 1)         begin : g_chk_reg    $fatal(1, "reg'(3)");             end
    if (C_PKG != 5)         begin : g_chk_pkg    $fatal(1, "package int'");        end
    if (C_K != 5'b01001)    begin : g_chk_k      $fatal(1, "package struct constant"); end

    wire [1:0] gen_x;
    for (genvar g = 0; g < int'(3'd2); g++) begin : g_lane   // a cast as a generate bound
        assign gen_x[g] = u8[g] ^ v8[g];
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_b23 <= '0; o_ints <= '0; o_intu <= '0; o_carry <= '0; o_sh <= '0; o_log <= '0;
            o_bit8 <= '0; o_negu <= '0; o_negs <= '0; o_fill <= '0; o_bits <= '0;
        end else begin
            o_b23 <= {bit'(2), bit'(3)};
            o_ints <= int'(s4);
            o_intu <= int'(u4);
            o_carry <= int'(u8 + v8);
            o_sh <= shortint'({u8, v8, 4'b0});
            o_log <= logic'(u8 > v8);
            o_bit8 <= bit'(u8);
            o_negu <= int'(u8) < 0;
            o_negs <= int'(s4) < 0;
            o_fill <= int'('1);
            o_bits <= $bits(int'(u8));
        end
    end
    always @(posedge clk) begin
        o_byte <= byte'(s4);
        o_long <= longint'(s8);
        o_integer <= integer'(u4);
        o_reg <= reg'(u8);
        o_k <= cast_builtin_pkg::K;
        o_idx <= u8[int'(3'd5)];
        o_gen <= gen_x;
        o_cs <= int'(s8) + int'(u8);
        o_cbits <= C_CARRY;
    end
endmodule
