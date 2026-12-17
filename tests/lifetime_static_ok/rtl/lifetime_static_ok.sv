module lifetime_static_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3,
    output logic [7:0] q_4,
    output logic [7:0] q_5
);
    // Static (keyword-less or `static`) subroutines: every local is written before it is read, so no storage.
    function static logic [7:0] f_kw(input logic [7:0] v);
        logic [7:0] t;
        t = v ^ 8'h5A;
        t = t + 8'd1;
        return t;
    endfunction
    function logic [7:0] f_implicit(input logic [7:0] v);
        static logic [7:0] t;
        t[3:0] = v[7:4];
        t[7:4] = v[3:0] + t[3:0];
        f_implicit = t;
    endfunction
    // An automatic initializer runs on every call (two calls per cycle).
    function logic [7:0] f_auto_init(input logic [7:0] v);
        automatic int x = 5;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    task t_out(input logic [7:0] v, output logic [7:0] o);
        logic [7:0] m;
        m = v << 1;
        o = m | 8'h01;
    endtask
    task static t_out2(input logic [7:0] v, output logic [7:0] o);
        o = ~v;
    endtask
    logic [7:0] y1, y2, y3, y4, y5, u, w;
    always_comb begin
        y1 = f_kw(a) + f_kw(b);
        y2 = f_implicit(a) ^ f_implicit(b);
        y3 = f_auto_init(a) + f_auto_init(b);
        t_out(a, u);
        t_out(b, w);
        y4 = u ^ w;
        t_out2(a, u);
        y5 = u + b;
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
            q_2 <= 8'h00;
            q_3 <= 8'h00;
            q_4 <= 8'h00;
            q_5 <= 8'h00;
        end else begin
            q_1 <= y1;
            q_2 <= y2;
            q_3 <= y3;
            q_4 <= y4;
            q_5 <= y5;
        end
endmodule
