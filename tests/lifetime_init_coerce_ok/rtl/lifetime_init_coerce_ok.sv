// A declaration initializer is converted like the right side of an assignment to the variable.
module lifetime_init_coerce_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [63:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3,
    output logic [7:0] q_4
);
    typedef enum logic [1:0] {IDLE, RUN, DONE} st_t;
    typedef enum logic [7:0] {E0 = 8'h00, E1 = 8'h5A} wide_t;
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pair_t;
    function automatic logic [63:0] f_fill(input logic [7:0] v);
        logic [63:0] x = '1;
        x[7:0] = x[7:0] ^ v;
        return x;
    endfunction
    function automatic logic [7:0] f_enum_to_logic(input logic [7:0] v);
        logic [7:0] x = E1;
        return x ^ v;
    endfunction
    function automatic logic [7:0] f_enum_var(input logic [7:0] v);
        st_t s = RUN;
        return (s == RUN) ? v : ~v;
    endfunction
    function automatic logic [7:0] f_struct(input logic [7:0] v);
        pair_t p = '{hi: 4'h3, lo: 4'hC};
        p.lo = p.lo ^ v[3:0];
        return {p.hi, p.lo};
    endfunction
    logic [63:0] y1;
    logic [7:0] y2, y3, y4;
    always_comb begin
        y1 = f_fill(a);
        y2 = f_enum_to_logic(a);
        y3 = f_enum_var(b);
        y4 = f_struct(a);
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= '0;
            q_2 <= '0;
            q_3 <= '0;
            q_4 <= '0;
        end else begin
            q_1 <= y1;
            q_2 <= y2;
            q_3 <= y3;
            q_4 <= y4;
        end
endmodule
