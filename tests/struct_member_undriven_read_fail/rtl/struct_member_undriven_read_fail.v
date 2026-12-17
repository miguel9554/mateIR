// Member s.b is read (it feeds a flop) but nothing ever drives it.
module struct_member_undriven_read_fail (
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

    assign s.a = in_data;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= s.a ^ s.b;
    end
endmodule
