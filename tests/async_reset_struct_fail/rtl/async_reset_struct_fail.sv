module async_reset_struct_fail(input logic clk, rst_n, input logic d, output logic b);
    typedef struct packed {logic a, b;} state_t;
    state_t q;
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q.a <= '0;
        else begin
            q.a <= d;
            q.b <= ~d;
        end
    assign b = q.b;
endmodule
