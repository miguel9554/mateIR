/* verilator lint_off MULTIDRIVEN */
/* verilator lint_off ALWCOMBORDER */
/* verilator lint_off UNOPTFLAT */
// Packed array of structs written element by element by one always_comb per generate iteration,
// each reading the element an earlier iteration wrote; plus a field-wise write of one element.
module comb_packed_struct_array_genfor_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] x,
    output logic [3:0] q_1,
    output logic [3:0] q_2
);
    typedef struct packed { logic [1:0] hi; logic [1:0] lo; } e_t;
    e_t [4:0] ps;
    e_t [1:0] pf;

    assign ps[0] = e_t'(x);
    for (genvar i = 0; i < 4; i++) begin : g
        always_comb ps[i+1] = ps[i] ^ e_t'(4'b0110);
    end

    always_comb begin
        pf[0].hi = x[1:0];
        pf[0].lo = x[3:2];
        pf[1] = pf[0] ^ e_t'(4'b1001);
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_1 <= 4'h0;
        else        q_1 <= ps[4];
    always_ff @(posedge clk)
        q_2 <= pf[1];
endmodule
