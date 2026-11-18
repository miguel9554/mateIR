/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// (1) A named-type cast of a wider constant keeps only the target-width bits (IEEE 1800-2023
// 6.24.1): n_t'(8'hF5) is 4'h5, e_t'(8'hF5) is 2'b01, whatever the width they are then widened to.
// (2) A ?: with an unsized constant arm (32 bits) and a narrow arm, used as a self-determined
// index, evaluates at max(32, 4) bits (11.4.11); the narrow arm is zero-extended.
module const_cast_stale_mux_arm_ext (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  idx,
    input  wire [7:0]  d,
    output reg  [15:0] z_r,
    output reg  [31:0] i_r,
    output reg         q_r,
    output reg         q_n,
    output reg  [3:0]  m_n
);
    typedef struct packed {logic [3:0] f;} n_t;
    typedef enum logic [1:0] {A, B, C} e_t;

    wire [15:0] z = n_t'(8'hF5);
    wire [31:0] i = e_t'(8'hF5);
    wire        q = d[(idx >= 7 ? 0 : idx)];
    wire [3:0]  m = (idx[0] ? 0 : idx);

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            z_r <= 16'h0;
            i_r <= 32'h0;
            q_r <= 1'b0;
        end else begin
            z_r <= z;
            i_r <= i;
            q_r <= q;
        end
    end
    always @(posedge clk) begin
        q_n <= d[(idx >= 5 ? 0 : idx)];
        m_n <= m;
    end
endmodule
