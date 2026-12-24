module vector_part_select_pattern(
    input logic clk, rst_n,
    input logic [3:0] d,
    output logic [7:0] q, q_plain
);
    function automatic logic [3:0] pick(input logic [3:0] words [0:0]);
        pick = words[0];
    endfunction
    function automatic logic [7:0] constant_pattern();
        logic [7:0] v;
        v = '0;
        v[7:4] = '{1'b1, 1'b0, 1'b1, 1'b0};
        return v;
    endfunction
    localparam logic [3:0] WORDS [0:0] = '{4'h5};
    localparam logic [3:0] PICKED = pick(WORDS);
    localparam logic [7:0] CONSTANT = constant_pattern();
    logic [7:0] result;
    always_comb begin
        result[3:0] = PICKED ^ CONSTANT[7:4];
        result[7:4] = '{d[0], d[1], d[2], d[3]};
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= result;
    always_ff @(posedge clk) q_plain <= result;
endmodule
