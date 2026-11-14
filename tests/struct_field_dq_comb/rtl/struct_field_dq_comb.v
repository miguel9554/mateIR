module struct_field_dq_comb (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [1:0]  sel,
    input  logic        en,
    input  logic [7:0]  a,
    input  logic [3:0]  b,
    output logic [38:0] o_u_arst,
    output logic [35:0] o_p_arst,
    output logic [38:0] o_u_norst,
    output logic [35:0] o_p_norst
);
    // Struct fields named d and q (different widths/types than the struct),
    // in combinational (not flop) variables.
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

    u_t us_case, us_if, us_fbf;
    p_t ps_case, ps_if, ps_whole, ps_fbf;
    p_t ps_a, ps_b, ps_c, ps_d;

    always_comb begin
        us_case.e = b[2:0];
        unique case (sel)
            2'd0: begin us_case.d = a;           us_case.q = E0; end
            2'd1: begin us_case.d = ~a;          us_case.q = E1; end
            2'd2: begin us_case.d = a ^ 8'h5a;   us_case.q = E2; end
            2'd3: begin us_case.d = a + 8'd3;    us_case.q = E3; end
        endcase
    end

    always_comb begin
        us_if.d = a;
        us_if.e = b[2:0];
        if (en) begin
            us_if.q = E3;
            us_if.d = ~a;
        end else begin
            us_if.q = E1;
        end
    end

    assign us_fbf.d = a + 8'd1;
    assign us_fbf.q = e_t'(b[1:0]);
    assign us_fbf.e = b[3:1];

    always_comb begin
        ps_case.e = b[3];
        unique case (sel)
            2'd0: begin ps_case.d = a[5:0];          ps_case.q = E3; end
            2'd1: begin ps_case.d = ~a[5:0];         ps_case.q = E2; end
            2'd2: begin ps_case.d = a[7:2] ^ 6'h15;  ps_case.q = E1; end
            2'd3: begin ps_case.d = a[5:0] + 6'd3;   ps_case.q = E0; end
        endcase
    end

    always_comb begin
        ps_if.d = a[7:2];
        ps_if.e = b[0];
        if (en) begin
            ps_if.q = E2;
            ps_if.d = ~a[7:2];
        end else begin
            ps_if.q = E0;
        end
    end

    assign ps_a = {a[5:0], E1, b[0]};
    assign ps_b = {a[7:2], E2, b[1]};
    assign ps_c = {~a[5:0], E3, b[2]};
    assign ps_d = {~a[7:2], E0, b[3]};

    always_comb begin
        unique case (sel)
            2'd0: ps_whole = ps_a;
            2'd1: ps_whole = ps_b;
            2'd2: ps_whole = ps_c;
            2'd3: ps_whole = ps_d;
        endcase
    end

    assign ps_fbf.d = a[6:1] + 6'd1;
    assign ps_fbf.q = e_t'(b[3:2]);
    assign ps_fbf.e = en;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            o_u_arst <= '0;
            o_p_arst <= '0;
        end else begin
            o_u_arst <= {us_case.d, us_case.q, us_case.e,
                         us_if.d, us_if.q, us_if.e,
                         us_fbf.d, us_fbf.q, us_fbf.e};
            o_p_arst <= {ps_case, ps_if, ps_whole, ps_fbf};
        end
    end

    always_ff @(posedge clk) begin
        o_u_norst <= {us_fbf.d, us_fbf.q, us_fbf.e,
                      us_case.d, us_case.q, us_case.e,
                      us_if.d, us_if.q, us_if.e};
        o_p_norst <= {ps_fbf, ps_whole, ps_case, ps_if};
    end
endmodule
