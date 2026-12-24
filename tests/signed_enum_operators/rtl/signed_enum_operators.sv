module signed_enum_operators(
    input logic clk, rst_n, c,
    input logic [7:0] d,
    output logic [42:0] q, q_plain
);
    typedef enum logic signed [3:0] {N = -4'sd7, P = 4'sd1} e_t;
    typedef enum int {NEG = -1, ZERO = 0} i_t;
    typedef struct packed {logic [7:0] upper, lower;} wide_t;
    localparam wide_t EXTENDED = wide_t'(N);
    e_t e, f_result;
    i_t i;
    logic [7:0] mem [-1:0];
    assign e = c ? N : e_t'(d[3:0]);
    assign i = c ? NEG : ZERO;
    assign mem[-1] = d;
    assign mem[0] = ~d;
    function automatic e_t f(input logic choose_negative);
        f = choose_negative ? N : P;
    endfunction
    assign f_result = f(c);
    wire signed [7:0] x = d;
    /* verilator lint_off WIDTHEXPAND */
    wire [42:0] result = {16'(e) < 0, f_result < 0, f(c) < 0,
                          {c ? e : x}, mem[i], 8'(e + 4'sd1), EXTENDED};
    /* verilator lint_on WIDTHEXPAND */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
