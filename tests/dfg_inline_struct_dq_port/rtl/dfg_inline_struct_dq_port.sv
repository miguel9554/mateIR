typedef struct packed { logic [7:0] d; logic [7:0] q; } dq_t;

module dfg_inline_struct_dq_port_sub (
    input  logic [7:0] a_i,
    input  logic [7:0] b_i,
    output dq_t s_o
);
    assign s_o.d = a_i + b_i;
    assign s_o.q = a_i ^ b_i;
endmodule

module dfg_inline_struct_dq_port (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a_i,
    input  logic [7:0] b_i,
    output logic [7:0] d_o,
    output logic [7:0] q_o
);
    dq_t s;
    dfg_inline_struct_dq_port_sub u_sub (.a_i(a_i), .b_i(b_i), .s_o(s));
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            d_o <= 8'h00;
            q_o <= 8'h00;
        end else begin
            d_o <= s.d;
            q_o <= s.q;
        end
    end
endmodule
