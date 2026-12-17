module union_in_struct(
    input logic clk, rst_n,
    input logic [7:0] d,
    input logic [1:0] i,
    output logic [15:0] q, q_plain
);
    logic [15:0] result;
    typedef struct packed { logic [3:0] hi, lo; } hl_t;
    typedef union packed { logic [7:0] raw; hl_t hl; } u_t;
    typedef struct packed { logic v; u_t u; } record_t;
    typedef struct packed { logic [3:0] upper; u_t u; logic [3:0] pad; } payload_t;
    typedef union packed { logic [15:0] raw; payload_t payload; } outer_t;
    record_t record, copied;
    outer_t outer;
    always_comb begin
        record = '{v:1'b1, u:d};
        copied = record;
        outer.raw = {d, ~d};
        outer.payload.u.hl.hi[2] = d[0];
        outer.payload.u.hl.hi[i] = d[1];
        result = outer.raw ^ {copied.v, 10'b0, outer.payload.u.hl.hi[i], copied.u.hl.hi};
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
