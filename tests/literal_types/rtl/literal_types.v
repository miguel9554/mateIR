// IEEE 1800-2023 5.7.1 literal types: unsized decimal is signed 32, sized is unsigned unless 's,
// unsized based is 32 bits, underscores are allowed in sizes/digits, wide literals keep all bits.
module literal_types (
    input  wire              clk,
    input  wire              rst_n,
    input  wire signed [7:0] s,
    input  wire        [7:0] u,
    output reg  [15:0]       slt_o,     // signed compare against unsized decimal
    output reg  [15:0]       sar_o,     // (s + 1) >>> 1, signed context
    output reg  [15:0]       mulneg_o,  // s * -1
    output reg  [15:0]       uinc_o,    // unsigned operand: unsigned context
    output reg  [15:0]       sh_add_o,  // 4'shF + 1
    output reg  [15:0]       sd200_o,   // 8'sd200 wraps to -56
    output reg  [15:0]       based_o,   // 'hFF + u
    output reg  [15:0]       under_o,   // [1_5:0] is 16 bits wide
    output reg  [15:0]       us_hex_o,  // 16'hFF_00
    output reg  [15:0]       wide_o,    // 72-bit literal
    output reg  [15:0]       sgncmp_o   // $signed(4'hF) < 0
);
    logic [1_5:0] w;
    logic [71:0]  wide;
    assign w    = {u, u};
    assign wide = 72'hAB_CDEF_0123_4567_89AB ^ {u, u, u, u, u, u, u, u, u};

    // async reset flops
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            slt_o    <= 16'h0;
            sar_o    <= 16'h0;
            mulneg_o <= 16'h0;
            uinc_o   <= 16'h0;
            sh_add_o <= 16'h0;
            sd200_o  <= 16'h0;
        end else begin
            slt_o    <= (s < 1) ? 16'hAAAA : 16'h5555;
            sar_o    <= s + 1 >>> 1;
            mulneg_o <= s * -1;
            uinc_o   <= u + 1;
            sh_add_o <= 4'shF + 1;
            sd200_o  <= 8'sd200;
        end
    end

    // flops without reset
    always @(posedge clk) begin
        based_o  <= 'hFF + u;
        under_o  <= w;
        us_hex_o <= 16'hFF_00 ^ u;
        wide_o   <= wide[71:56] ^ wide[15:0];
        sgncmp_o <= ($signed(4'hF) < 0) ? 16'hAAAA : 16'h5555;
    end
endmodule
