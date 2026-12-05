// Nested generate block and for-generate body: localparam -> typedef -> localparam chains.
module gen_nested_order (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [15:0] y
);
    localparam int W = 8;
    generate
        for (genvar i = 0; i < 2; i++) begin : lp
            localparam int W = 2 + i;
            typedef struct packed { logic [W-1:0] f; } t_t;
            localparam int K = W * 2;
            t_t s;
            assign s = a[W-1:0];
            if (1) begin : n
                localparam int W = K;
                typedef struct packed { logic [W-1:0] f; } u_t;
                localparam int Q = W + 1;
                u_t u;
                assign u = a[W-1:0];
                assign y[8*i +: 8] = 8'(u.f) + 8'(s.f) + 8'(Q);
            end
        end
    endgenerate
endmodule
