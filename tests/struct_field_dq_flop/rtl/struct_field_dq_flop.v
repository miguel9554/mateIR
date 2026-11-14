module struct_field_dq_flop (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [1:0]  sel,
    input  logic        en,
    input  logic [7:0]  a,
    input  logic [3:0]  b,
    output logic [12:0] o_u_arst,
    output logic [8:0]  o_p_arst,
    output logic [12:0] o_u_norst,
    output logic [8:0]  o_p_norst
);
    // Flop structs with fields named d and q.
    typedef enum logic [1:0] {E0, E1, E2, E3} e_t;

    typedef struct {
        logic [7:0] d;
        e_t         q;
        logic [2:0] e;
    } u_t;

    typedef struct packed {
        logic [5:0] d;
        e_t         q;
        logic       e;
    } p_t;

    u_t us_a, us_n;
    p_t ps_a, ps_n;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            us_a.d <= 8'h0;
            us_a.q <= E0;
            us_a.e <= 3'h0;
            ps_a   <= '0;
        end else begin
            us_a.d <= a;
            if (en) us_a.q <= e_t'(sel);
            us_a.e <= b[2:0];
            unique case (sel)
                2'd0: ps_a.d <= a[5:0];
                2'd1: ps_a.d <= ~a[5:0];
                2'd2: ps_a.d <= a[7:2];
                2'd3: ps_a.d <= a[6:1];
            endcase
            ps_a.q <= e_t'(b[1:0]);
            ps_a.e <= en;
        end
    end

    always_ff @(posedge clk) begin
        us_n.d <= ~a;
        us_n.q <= en ? E3 : e_t'(sel);
        us_n.e <= b[3:1];
        ps_n.d <= us_a.d[5:0] ^ ps_a.d;
        ps_n.q <= us_a.q;
        ps_n.e <= ps_a.e;
    end

    assign o_u_arst  = {us_a.d, us_a.q, us_a.e};
    assign o_p_arst  = ps_a;
    assign o_u_norst = {us_n.d, us_n.q, us_n.e};
    assign o_p_norst = ps_n;
endmodule
