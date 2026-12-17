// $bits does not evaluate its argument (IEEE 1800-2023 20.6.2): asking the width of a variable
// the block has not assigned yet is not a read of it.
module bits_unevaluated_operand (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] d,
    output logic [7:0] bits_whole,
    output logic [7:0] bits_member,
    output logic [7:0] bits_select,
    output logic [7:0] bits_expr,
    output logic [7:0] data_out
);
    typedef struct packed {
        logic [2:0] a;
        logic [4:0] b;
    } pair_t;

    logic [7:0] v;
    pair_t      s;
    logic [7:0] w_whole, w_member, w_select, w_expr;

    always_comb begin
        // Every $bits below precedes the assignment of v / s.
        w_whole  = 8'($bits(v));
        w_member = 8'($bits(s.b));
        w_select = 8'($bits(v[5:2]));
        w_expr   = 8'($bits({v, s.a})) + 8'($bits(v & {5'd0, s.a}));
        v = d;
        s = d ^ 8'h5a;
    end

    // Flops with asynchronous reset.
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            bits_whole  <= 8'd0;
            bits_member <= 8'd0;
            bits_select <= 8'd0;
            bits_expr   <= 8'd0;
        end else begin
            bits_whole  <= w_whole;
            bits_member <= w_member;
            bits_select <= w_select;
            bits_expr   <= w_expr;
        end
    end

    // Flop without reset.
    always_ff @(posedge clk) begin
        data_out <= v ^ s;
    end
endmodule
