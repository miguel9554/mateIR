module union_flop(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    typedef struct packed { logic [3:0] top_bits; u_t u; logic [3:0] pad; } payload_t;
    typedef union packed { logic [15:0] raw; payload_t payload; } outer_t;
    outer_t uq;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) uq <= '0;
        else if (d[7]) uq.raw <= {d, ~d};
        else if (d[6]) uq.payload.u.hl.hi[i] <= d[0];
        else if (d[5]) uq.payload.u.hl.hi[1] <= d[1];
        else uq.payload.u.hl.lo <= d[3:0];
    end
    assign result = uq.raw ^ {15'b0, uq.payload.u.hl.hi[i]};
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
