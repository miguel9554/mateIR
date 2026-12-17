// Element 1 of the struct array never gets its member 'b' driven, and it is read.
module struct_array_member_undriven_read_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    typedef struct packed {
        logic a;
        logic b;
    } pair_t;
    pair_t arr [2];

    assign arr[0].a = in_data;
    assign arr[0].b = ~in_data;
    assign arr[1].a = in_data;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= arr[0].b ^ arr[1].b;
    end
endmodule
