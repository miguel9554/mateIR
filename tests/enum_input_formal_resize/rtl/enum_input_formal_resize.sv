module enum_input_formal_resize(
    input logic clk, rst_n,
    input logic [3:0] d,
    output logic [16:0] q, q_plain
);
    typedef enum logic [1:0] {A, B, C, D} unsigned_e;
    typedef enum logic signed [3:0] {NEG = -4'sd7, ZERO = 4'sd0} signed_e;

    function automatic unsigned_e unsigned_result(input logic [1:0] x);
        return unsigned_e'(x);
    endfunction
    function automatic logic reduce(input logic [7:0] x);
        return &x;
    endfunction
    function automatic logic signed [7:0] extend(input logic signed [7:0] x);
        return x;
    endfunction

    signed_e value;
    assign value = signed_e'(d);
    /* verilator lint_off WIDTHEXPAND */
    wire [16:0] result = {reduce(unsigned_result(d[1:0])), extend(value), extend(NEG)};
    /* verilator lint_on WIDTHEXPAND */
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
