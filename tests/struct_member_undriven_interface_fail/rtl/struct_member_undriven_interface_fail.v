// A struct member of an interface instance that nothing drives.
typedef struct packed {
    logic a;
    logic b;
} struct_member_undriven_interface_pair_t;

interface struct_member_undriven_interface_if;
    struct_member_undriven_interface_pair_t m;
endinterface

module struct_member_undriven_interface_fail (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       in_data,
    output reg        out_data
);
    struct_member_undriven_interface_if bus ();
    assign bus.m.a = in_data;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 1'b0;
        else        out_data <= bus.m.a;
    end
endmodule
