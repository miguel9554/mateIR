/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Parameters keep their declared (or, untyped, their value's) width and sign (IEEE 1800-2023
// 6.20.2), and integer literals keep their 5.7.1 type, through concat, compare, arithmetic,
// generate-if, part-select widths and case items. All constructs here are ones the compiler
// handled before literal typing; they must not regress.
module param_literal_types (
    input  wire              clk,
    input  wire              rst_n,
    input  wire signed [7:0] s,
    input  wire        [7:0] u,
    output reg  [15:0]       cat_o,     // {P,u}: P is 8 bits wide
    output reg  [15:0]       cat1_o,    // {P}+u: signed param, unsigned context
    output reg  [15:0]       eq_o,      // P == 8'd200
    output reg  [15:0]       lt_o,      // P < u
    output reg  [15:0]       pu_o,      // {PU,u}
    output reg  [15:0]       x8_o,      // untyped X8 = 8'sd200: X8 + u
    output reg  [15:0]       x8cat_o,   // {X8,u}
    output reg  [15:0]       gen_o,     // generate-if with mixed-sign literals
    output reg  [15:0]       slt_o,     // 4'shF < 4'd1
    output reg  [15:0]       wext_o,    // 8'shFF + 8'd0 into 16 bits
    output reg  [15:0]       sum_o,     // 4'shF + 4'd1
    output reg  [15:0]       div_o,     // 8'shF0 / 8'd2
    output reg  [15:0]       wide_o,    // 'sh7_0000_0000 is 36 bits wide
    output reg  [15:0]       bits_o,    // $bits('sh7_0000_0000)
    output reg  [15:0]       part_o,    // part-select width from a signed param
    output reg  [15:0]       case_o,    // case items typed by params
    output reg  [15:0]       selc_o,    // case (1'sb1)
    output reg  [15:0]       selp_o     // case on a 1-bit signed param
);
    parameter signed [7:0] P = 8'sd200;
    localparam [7:0]       PU = 8'd200;
    localparam             X8 = 8'sd200;
    localparam signed [7:0] W = 8'sd4;
    localparam signed [1:0] PS = 2'sb11;
    localparam [1:0]        PC = 2'd2;
    localparam logic signed [0:0] ONE = 1'sb1;

    logic [63:0] big;
    logic [15:0] ext;
    logic [15:0] gen_w;
    logic [15:0] sel_w;
    logic [15:0] selp_w;
    logic [15:0] case_w;
    logic [15:0] part_w;
    assign big = 'sh7_0000_0000;
    assign ext = 8'shFF + 8'd0;
    assign part_w = {8'h0, u} >> W;

    generate
        if (8'sd200 == 8'd200) begin : g_eq
            assign gen_w = 16'h1111 ^ {8'h0, u};
        end else begin : g_ne
            assign gen_w = 16'h2222 ^ {8'h0, u};
        end
    endgenerate

    always_comb begin
        case (u[1:0])
            PC: case_w = 16'h00C0;
            PS: case_w = 16'h000F;
            default: case_w = 16'h0033;
        endcase
        case (1'sb1)
            u[0]: sel_w = 16'hAAAA;
            default: sel_w = 16'h5555;
        endcase
        case (ONE)
            u[1]: selp_w = 16'hAAAA;
            default: selp_w = 16'h5555;
        endcase
    end

    // async reset flops
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            cat_o   <= 16'h0;
            cat1_o  <= 16'h0;
            eq_o    <= 16'h0;
            lt_o    <= 16'h0;
            pu_o    <= 16'h0;
            x8_o    <= 16'h0;
            x8cat_o <= 16'h0;
            gen_o   <= 16'h0;
            slt_o   <= 16'h0;
        end else begin
            cat_o   <= {P, u};
            cat1_o  <= {P} + u;
            eq_o    <= (P == 8'd200) ? 16'hAAAA : 16'h5555;
            lt_o    <= (P < u) ? 16'hAAAA : 16'h5555;
            pu_o    <= {PU, u};
            x8_o    <= X8 + u;
            x8cat_o <= {X8, u};
            gen_o   <= gen_w;
            slt_o   <= (4'shF < 4'd1) ? 16'hAAAA : 16'h5555;
        end
    end

    // flops without reset
    always @(posedge clk) begin
        wext_o <= ext;
        sum_o  <= 4'shF + 4'd1;
        div_o  <= 8'shF0 / 8'd2;
        wide_o <= big[35:20] ^ {8'h0, u};
        bits_o <= $bits('sh7_0000_0000);
        part_o <= part_w;
        case_o <= case_w;
        selc_o <= sel_w;
        selp_o <= selp_w;
    end
endmodule
