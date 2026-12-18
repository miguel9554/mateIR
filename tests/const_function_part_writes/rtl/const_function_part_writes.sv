/* verilator lint_off ASCRANGE */
package const_function_part_writes_pkg;
    typedef logic signed [3:0] signed_t;
    typedef struct packed { logic [3:0] m; } word_t;
    typedef struct packed { logic [2:5][3:2][3:0] a; } cfg_t;

    function automatic int part_writes(input logic [7:0] seed, input int i, input int j);
        logic [7:0] x = seed;
        word_t a = '{m:4'd1};
        signed_t arr[2:5] = '{default:'0};
        logic [7:0] unsigned_element[5:2] = '{default:'0};
        cfg_t cfg;
        /* verilator lint_off WIDTHTRUNC */
        x[7:4] = 6'h3a;
        /* verilator lint_on WIDTHTRUNC */
        x[i*4 +: 4] = 4'h5;
        x[j -: 2] = 2'b11;
        a.m += 3;
        arr[2+i] = -3;
        arr[2+i]++;
        /* verilator lint_off WIDTHEXPAND */
        unsigned_element[5-i] = arr[2+i];
        /* verilator lint_on WIDTHEXPAND */
        cfg.a[2+i][j+1] = 3;
        for (; cfg.a[2+i][j+1] > 1; --cfg.a[2+i][j+1]);
        return 32'({x, a.m, unsigned_element[5-i], cfg.a[2+i][j+1]});
    endfunction

    function automatic logic [7:0] runtime_parts(input logic [7:0] x, input int i);
        x[7:4] = 4'ha;
        x[i*4 +: 4] += 4'd1;
        x[1 -: 2] -= 2'd1;
        return x;
    endfunction

    localparam int Parts = part_writes(8'h00, 0, 2);
    localparam logic [7:0] Runtime = runtime_parts(8'h05, 0);
endpackage

module const_function_part_writes (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_part_writes_pkg::*;
    if (Parts != 32'h00A74FE1) $fatal(1, "expected 32'h00A74FE1 for Parts, got %h", Parts);
    if (Runtime != 8'hA5) $fatal(1, "expected 8'hA5 for Runtime, got %h", Runtime);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= Parts ^ 32'(Runtime);
    end
    always_ff @(posedge clk) runtime_o <= 32'(runtime_parts(x, 32'(x[0])));
endmodule
