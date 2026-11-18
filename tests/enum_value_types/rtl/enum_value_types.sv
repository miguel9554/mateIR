/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Enum member values are constants of the base type (IEEE 1800-2023 6.19): an implicit value is
// the previous one + 1 at the base type, an explicit one is converted to it, and a base wider
// than 64 bits keeps its full values.
module enum_value_types (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] u,
    output reg  [15:0] small_o,  // {E_A, E_B, E_C, E_D}        -> 16'h0789
    output reg  [15:0] int_o,    // I_B after I_A = 5           -> 6
    output reg  [15:0] ibits_o,  // $bits(I_B)                  -> 32
    output reg  [15:0] sgn_o,    // S_N after S_M = -8, signed  -> 16'hFFF9
    output reg  [70:0] wide_o,   // a wide_e state picked by u
    output reg  [7:0]  wflags_o, // compares and a cast on the wide state
    output reg  [31:0] xall_o,   // int-base X_ALL = 32'hFFFF_FFFF (a bit pattern) -> 32'hFFFF_FFFF
    output reg  [15:0] scast_o   // 16'(signed'(S_N)), S_N = -7      -> 16'hFFF9
);
    typedef enum logic [3:0] {E_A, E_B = 4'd7, E_C, E_D} small_e;
    typedef enum {I_A = 5, I_B} int_e;
    typedef enum bit signed [3:0] {S_M = -8, S_N} sgn_e;
    typedef enum {X_ALL = 32'hFFFF_FFFF} xall_e;
    typedef enum logic [70:0] {
        W_ZERO,
        W_BIG  = 71'h40_0000_0000_0000_0001,
        W_NEXT,
        W_TOP  = 71'h7F_FFFF_FFFF_FFFF_FFFF
    } wide_e;

    wide_e st;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)              st <= W_ZERO;
        else if (u[1:0] == 2'd0) st <= W_ZERO;
        else if (u[1:0] == 2'd1) st <= W_BIG;
        else if (u[1:0] == 2'd2) st <= W_NEXT;
        else                     st <= W_TOP;
    end

    wire [15:0] small_w = {E_A, E_B, E_C, E_D};
    wire [15:0] int_w   = I_B;
    wire [15:0] ibits_w = $bits(I_B);
    wire [15:0] sgn_w   = S_N;
    wire [31:0] xall_w  = X_ALL;
    wire [15:0] scast_w = 16'(signed'(S_N));
    wire [7:0] wflags = {
        st == W_NEXT,
        st == W_TOP,
        st > W_BIG,
        st == wide_e'(71'h40_0000_0000_0000_0002),
        $bits(wide_e) == 71,
        W_NEXT[64],
        W_NEXT[1:0] == 2'd2,
        st == W_ZERO
    };

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            small_o  <= 16'h0;
            int_o    <= 16'h0;
            ibits_o  <= 16'h0;
            sgn_o    <= 16'h0;
            wide_o   <= 71'h0;
            wflags_o <= 8'h0;
            xall_o   <= 32'h0;
            scast_o  <= 16'h0;
        end else begin
            small_o  <= small_w ^ u;
            int_o    <= int_w ^ u;
            ibits_o  <= ibits_w ^ u;
            sgn_o    <= sgn_w ^ u;
            wide_o   <= st;
            wflags_o <= wflags ^ u[7:0];
            xall_o   <= xall_w ^ {2{u}};
            scast_o  <= scast_w ^ u;
        end
    end
endmodule
