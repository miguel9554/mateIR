// A struct declared in a named generate block, one member never driven.
module struct_member_undriven_generate_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    typedef struct packed {
        logic a;
        logic b;
    } pair_t;

    generate if (1) begin : g_blk
        pair_t gs;
        assign gs.a = in_data;
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) out_data <= 1'b0;
            else        out_data <= gs.a;
        end
    end endgenerate
endmodule
