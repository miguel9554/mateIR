/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off ENUMVALUE */
// A cast to an enum type converts like an assignment (IEEE 1800-2023 6.24.1): a wider operand is
// truncated, and the value need not be a member (static cast, 6.19.4).
module enum_cast_truncate (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [2:0] raw,
    output reg  [1:0] state_bits,
    output reg  [1:0] state_bits_n
);
    typedef enum logic [1:0] {
        ST_IDLE = 2'b00,
        ST_RUN  = 2'b01,
        ST_DONE = 2'b10
    } state_t;

    state_t state;

    always_comb begin
        state = state_t'(raw);
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) state_bits <= 2'b00;
        else        state_bits <= state;
    end
    always @(posedge clk) begin
        state_bits_n <= state;
    end
endmodule
