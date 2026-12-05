/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off ASCRANGE */
// Constant selects on localparams: bit, range, +:/-:, element, chained, on descending,
// ascending and offset packed dims, integer atoms and packed struct arrays.
module const_select_localparam (
    input wire clk,
    input wire rst_n,
    input wire [7:0] in,
    output reg [7:0] o_a,
    output reg [7:0] o_b,
    output reg [7:0] o_c,
    output reg [7:0] o_d,
    output reg [7:0] o_e,
    output reg [7:0] o_f,
    output reg [7:0] o_g,
    output reg [7:0] o_h
);
    typedef struct packed {logic [3:0] a; logic [3:0] b;} s_t;

    localparam logic [3:0][7:0] P = 32'hA1B2C3D4;
    localparam logic [0:3][7:0] Q = 32'hA1B2C3D4;
    localparam logic [5:2] R = 4'b1011;
    localparam logic [5:4][3:0] T = 8'hA5;
    localparam int I = 32'h12345678;
    localparam byte BY = 8'hA6;
    localparam s_t [1:0] S = 16'h1234;
    localparam s_t [3:2] S2 = 16'h5678;

    // descending multi-dim: range keeps numbering, +:/-: are flat
    localparam logic [7:0] p_elem   = P[2:1][1];
    localparam logic [7:0] p_bit_dn = {7'd0, P[3-:2][1]};
    localparam logic [7:0] p_bit_up = {7'd0, P[0+:3][6]};
    localparam logic [15:0] p_rng   = P[2:1];
    localparam logic [15:0] p_dn    = P[3-:2];
    // ascending multi-dim
    localparam logic [7:0] q_elem   = Q[1];
    localparam logic [7:0] q_chain  = Q[1:2][2];
    localparam logic [15:0] q_up    = Q[0+:2];
    localparam logic [7:0] q_bit_up = {7'd0, Q[0+:2][1]};
    localparam logic [15:0] q_dn    = Q[2-:2];
    // offset dims
    localparam logic [7:0] r_bit    = {7'd0, R[3]};
    localparam logic [7:0] r_bit5   = {7'd0, R[5]};
    localparam logic [7:0] r_rng    = {6'd0, R[5:4]};
    localparam logic [7:0] t_chain  = T[5:4][4];
    localparam logic [7:0] t_elem   = T[4];
    // integer atoms: plain vectors
    localparam logic [7:0] i_rng    = I[15:8];
    localparam logic [7:0] i_up     = I[4+:8];
    localparam logic [7:0] i_bit    = {7'd0, I[3]};
    localparam logic [7:0] by_rng   = {4'd0, BY[7:4]};
    localparam logic [7:0] by_bit   = {7'd0, BY[1]};
    // packed struct arrays
    localparam logic [7:0] s_elem   = S[1];
    localparam logic [7:0] s_elem0  = S[0];
    localparam logic [7:0] s2_elem  = S2[3];
    localparam logic [7:0] s2_elem2 = S2[2];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_a <= 8'd0; o_b <= 8'd0; o_c <= 8'd0; o_d <= 8'd0;
            o_e <= 8'd0; o_f <= 8'd0; o_g <= 8'd0; o_h <= 8'd0;
        end else begin
            o_a <= in ^ p_elem ^ {p_rng[15:8]} ^ p_dn[7:0] ^ {7'd0, p_bit_dn[0]} ^ {6'd0, p_bit_up[0], 1'b0};
            o_b <= in ^ q_elem ^ q_chain ^ q_up[7:0] ^ q_dn[15:8] ^ {7'd0, q_bit_up[0]};
            o_c <= in ^ r_bit ^ {r_bit5[0], 7'd0} ^ {r_rng[1:0], 6'd0} ^ t_chain;
            o_d <= in ^ t_elem ^ i_rng ^ i_up;
            o_e <= in ^ i_bit ^ by_rng ^ by_bit;
            o_f <= in ^ s_elem ^ s2_elem;
            o_g <= in ^ s_elem0 ^ s2_elem2;
            o_h <= in ^ p_dn[15:8] ^ p_rng[7:0] ^ q_dn[7:0];
        end
    end
endmodule
