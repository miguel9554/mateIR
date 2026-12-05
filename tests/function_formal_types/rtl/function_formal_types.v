/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
// Function formals and locals have their declared types (IEEE 1800-2023 13.3, 13.4): an untyped
// formal is logic, or inherits the previous formal type; reads of them can be selected and sized.
module function_formal_types (
    input  wire              clk,
    input  wire              rst_n,
    input  wire        [7:0] a,
    input  wire        [7:0] b,
    input  wire signed [7:0] s,
    input  wire        [2:0] k,
    output reg         [7:0] sel_o,
    output reg         [7:0] cat_o,
    output reg         [7:0] sgn_o,
    output reg         [7:0] loc_o,
    output reg         [7:0] ret_o,
    output reg         [7:0] truth_o
);
    // First formal without a type is implicit logic (1 bit); `x` inherits nothing here
    // because its direction is explicit.
    function automatic logic bit_at(input [15:0] v, input [2:0] i);
        bit_at = v[i + 1];                 // compound selector on a formal
    endfunction

    function automatic [7:0] cat_formals(input [3:0] p, q);
        cat_formals = {p, q};              // q inherits p's type (4 bits)
    endfunction

    function automatic [7:0] sgn(input signed [7:0] v, input [7:0] w);
        logic signed [7:0] t;              // typed local
        t = v;
        sgn = t + w;
    endfunction

    function automatic [7:0] loc_sel(input [7:0] v);
        logic [7:0] t;
        t = v ^ 8'h5A;
        loc_sel = {7'b0, t[3]} + t[1:0];   // select on a typed local
    endfunction

    function automatic [3:0] ret_sel(input [7:0] v);
        ret_sel = v[7:4];
        ret_sel = {ret_sel[2:0], ret_sel[3]}; // read of the return variable, then a select
    endfunction

    function automatic logic truth(input [7:0] v);
        truth = !v && v[0] || (v[7] && !v);   // 8-bit formal as a logical operand
    endfunction

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            sel_o <= 8'h0; cat_o <= 8'h0; sgn_o <= 8'h0;
        end else begin
            sel_o <= {7'b0, bit_at({b, a}, k)};
            cat_o <= cat_formals(a[3:0], b[7:4]);
            sgn_o <= sgn(s, a);
        end
    end
    always @(posedge clk) begin
        loc_o   <= loc_sel(b);
        ret_o   <= {4'b0, ret_sel(a)};
        truth_o <= {7'b0, truth(a & b)};
    end
endmodule
