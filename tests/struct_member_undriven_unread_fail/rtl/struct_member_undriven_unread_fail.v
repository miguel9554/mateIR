// 'never' is neither driven nor read: every member of it is still an error.
module struct_member_undriven_unread_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    typedef struct packed {
        logic a;
        logic b;
    } pair_t;
    pair_t never;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= in_data;
    end
endmodule
