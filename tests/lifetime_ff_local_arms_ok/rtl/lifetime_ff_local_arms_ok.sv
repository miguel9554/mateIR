// Locals in always_ff written in if/case arms, struct local initializer, and a local read after a
// nonblocking write to a flop (it reads q).
module lifetime_ff_local_arms_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3,
    output logic [7:0] r,
    output logic [7:0] y
);
    typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pair_t;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q_1 <= 8'h00;
        else begin
            automatic logic [7:0] t;
            t = a;
            if (b[0]) t = b;
            q_1 <= t;
        end
    end

    always_ff @(posedge clk) begin
        automatic logic [7:0] t;
        case (b[1:0])
            2'd0:    t = a;
            default: t = b;
        endcase
        q_2 <= t;
    end

    always_ff @(posedge clk) begin
        automatic pair_t p = '{hi: a[7:4], lo: a[3:0]};
        q_3 <= {p.lo, p.hi};
    end

    always_ff @(posedge clk) begin
        automatic logic [7:0] t;
        r <= r + a;
        t = r;      // reads q (old r), not r + a
        y <= t;
    end
endmodule
