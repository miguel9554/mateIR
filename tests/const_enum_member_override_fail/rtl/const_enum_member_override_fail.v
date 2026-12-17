typedef enum logic [1:0] { E0, E1, E2 } e_t;
typedef struct packed { logic [1:0] N; logic [1:0] x; } integral_member_t;

module const_enum_member_override_child #(parameter e_t P = E0) ();
endmodule

module const_enum_member_override_fail (
    input wire clk,
    input wire rst_n
);
    localparam integral_member_t C = '{2'd2, 2'd1};
    const_enum_member_override_child #(.P(C.N)) u_child ();
endmodule
