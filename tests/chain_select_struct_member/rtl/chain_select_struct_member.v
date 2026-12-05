// Chained selects after a packed-struct member access.
module chain_select_struct_member (
    input wire clk,
    input wire rst_n,
    input wire [39:0] in,
    input wire [1:0] k,
    output reg [3:0] r_rng,     // s.f[2:1][1]  == s.f[1]
    output reg [3:0] r_dyn,     // s.f[k]
    output reg [1:0] r_dynbit,  // s.f[k][2:1]
    output reg [3:0] r_free     // no async reset
);
    typedef struct packed {
        logic [3:0][3:0] f;
        logic [7:0] g;
    } s_t;
    s_t s;
    assign s = in[23:0];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rng <= 4'd0;
            r_dyn <= 4'd0;
            r_dynbit <= 2'd0;
        end else begin
            r_rng <= s.f[2:1][1];
            r_dyn <= s.f[k];
            r_dynbit <= s.f[k][2:1];
        end
    end

    always_ff @(posedge clk) begin
        r_free <= s.f[3:2][3] ^ s.f[k];
    end
endmodule
