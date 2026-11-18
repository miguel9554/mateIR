/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// A genvar is a 32-bit signed integer (IEEE 1800-2023 27.4); a generate localparam has its
// declared type, an untyped one its value's type (6.20.2); a procedural loop variable has its
// declared type and wraps at its width (12.7.1).
module generate_int_types (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] u,
    output reg  [31:0] gbits_o,  // $bits(i) for i = 0, 1            -> {16'd32, 16'd32}
    output reg  [47:0] gcat_o,   // {i} for i = -1, zero-extended      -> 48'h0000_FFFF_FFFF
    output reg  [79:0] b_o,      // int B = 2**i - 1 for i = 0..4      -> 15, 7, 3, 1, 0
    output reg  [47:0] bcat_o,   // {B} for i = 32: 2**32 is 0, B = -1 -> 48'h0000_FFFF_FFFF
    output reg  [15:0] wbits_o,  // untyped W = i + 1: $bits(W)        -> 32
    output reg  [47:0] wcat_o,   // {W} for i = -2: W = -1             -> 48'h0000_FFFF_FFFF
    output reg  [7:0]  jsum_o,   // sum of {~j}, logic [3:0] j = 0..14 -> 8'd120
    output reg  [15:0] jbits_o,  // $bits(j)                           -> 4
    output reg  [15:0] kn_o,     // logic [3:0] k = 9; k != 15; k--    -> 10 (stops at the wrap)
    output reg  [7:0]  nib_o,    // generate-local enum typedef L = nib_t'(i + 3), i = 0..1 -> 8'h43
    output reg  [15:0] prs_o,    // generate-local packed struct typedef P = 8'h21, i = 0..1 -> 16'h2121
    output reg  [63:0] x_o,      // localparam [63:0] X = i << 40, i = 1: context 64 bits -> 2**40
    output reg  [31:0] y_o       // untyped Y = i << 40, i = 1: 32-bit signed           -> 0
);
    wire [31:0] gbits_w;
    wire [47:0] gcat_w, bcat_w, wcat_w;
    wire [79:0] b_w;
    wire [15:0] wbits_w;
    wire [7:0]  nib_w;
    wire [15:0] prs_w;
    wire [63:0] x_w;
    wire [31:0] y_w;

    for (genvar i = 0; i < 2; i++) begin : g_bits
        assign gbits_w[i*16 +: 16] = $bits(i);
    end
    for (genvar i = -1; i < 0; i++) begin : g_cat
        assign gcat_w = {i};
    end
    for (genvar i = 0; i < 5; i++) begin : g_b
        localparam int B = 2**i - 1;
        assign b_w[i*16 +: 16] = B;
    end
    for (genvar i = 32; i < 33; i++) begin : g_b32
        localparam int B = 2**i - 1;
        assign bcat_w = {B};
    end
    for (genvar i = -2; i < -1; i++) begin : g_w
        localparam W = i + 1;
        assign wbits_w = $bits(W);
        assign wcat_w = {W};
    end
    for (genvar i = 0; i < 2; i++) begin : g_nib
        typedef enum logic [3:0] {N0, N1, N2, N3, N4} nib_t;
        localparam nib_t L = nib_t'(i + 3);
        assign nib_w[i*4 +: 4] = L;
    end
    for (genvar i = 0; i < 2; i++) begin : g_prs
        typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pr_t;
        localparam pr_t P = 8'h21;
        assign prs_w[i*8 +: 8] = P;
    end
    for (genvar i = 1; i < 2; i++) begin : g_shl
        localparam [63:0] X = i << 40;
        localparam Y = i << 40;
        assign x_w = X;
        assign y_w = Y;
    end

    logic [7:0]  jsum;
    logic [15:0] jbits, kn;
    always_comb begin
        jsum = 8'd0;
        jbits = 16'd0;
        for (logic [3:0] j = 4'd0; j < 4'd15; j++) begin
            jsum = jsum + {~j};
            jbits = $bits(j);
        end
        kn = 16'd0;
        for (logic [3:0] k = 4'd9; k != 4'd15; k--) begin
            kn = kn + 16'd1;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            gbits_o <= 32'h0;
            gcat_o  <= 48'h0;
            b_o     <= 80'h0;
            bcat_o  <= 48'h0;
            wbits_o <= 16'h0;
            wcat_o  <= 48'h0;
            jsum_o  <= 8'h0;
            jbits_o <= 16'h0;
            kn_o    <= 16'h0;
            nib_o   <= 8'h0;
            prs_o   <= 16'h0;
            x_o     <= 64'h0;
            y_o     <= 32'h0;
        end else begin
            gbits_o <= gbits_w ^ {2{u}};
            gcat_o  <= gcat_w ^ {3{u}};
            b_o     <= b_w ^ {5{u}};
            bcat_o  <= bcat_w ^ {3{u}};
            wbits_o <= wbits_w ^ u;
            wcat_o  <= wcat_w ^ {3{u}};
            jsum_o  <= jsum ^ u[7:0];
            jbits_o <= jbits ^ u;
            kn_o    <= kn ^ u;
            nib_o   <= nib_w ^ u[7:0];
            prs_o   <= prs_w ^ u;
            x_o     <= x_w ^ {4{u}};
            y_o     <= y_w ^ {2{u}};
        end
    end
endmodule
