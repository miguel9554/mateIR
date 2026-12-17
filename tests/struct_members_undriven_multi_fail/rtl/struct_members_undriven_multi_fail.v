// Two undriven members, in two different structs, are both read: both are reported at once.
module struct_members_undriven_multi_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    typedef struct packed {
        logic a;
        logic b;
    } pair_t;
    pair_t s;
    pair_t t;

    assign s.a = in_data;
    assign t.a = in_data;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= s.b ^ t.b;
    end
endmodule
