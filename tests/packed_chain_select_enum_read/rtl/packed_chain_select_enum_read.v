// Bit-select of an enum value is a plain unsigned 1-bit value, not an enum.
module packed_chain_select_enum_read (
    input wire clk,
    input wire rst_n,
    input wire [31:0] in,
    output reg r_and,   // s[1] & in[5]
    output reg r_eq,    // s[0] == 1'b1
    output reg r_free   // no async reset
);
    typedef enum logic [2:0] {E0, E1, E2, E3, E4, E5, E6, E7} e_t;
    e_t s;
    assign s = e_t'(in[2:0]);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_and <= 1'b0;
            r_eq <= 1'b0;
        end else begin
            r_and <= s[1] & in[5];
            r_eq <= s[0] == 1'b1;
        end
    end

    always_ff @(posedge clk) begin
        r_free <= s[2] ^ in[9];
    end
endmodule
