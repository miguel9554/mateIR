package const_function_format_writes_pkg;
    function automatic logic [2:0] get_lane_int_formats(
        input logic [2:0] icfg, input logic [1:0] lanefmts
    );
        logic [2:0] res = '0;
        for (int fmt = 0; fmt < 2; fmt++)
            for (int ifmt = 0; ifmt < 3; ifmt++)
                res[ifmt] |= icfg[ifmt] && lanefmts[fmt];
        return res;
    endfunction

    function automatic logic [3:0] get_conv_lane_formats(input logic [1:0] fmts);
        logic [3:0] res;
        for (int fmt = 0; fmt < 2; fmt++) begin
            res[2*fmt] = fmts[fmt];
            res[2*fmt+1] = !fmts[fmt];
        end
        return res;
    endfunction

    localparam logic [2:0] Lane = get_lane_int_formats(3'b101, 2'b10);
    localparam logic [3:0] Conv = get_conv_lane_formats(2'b10);
endpackage

module const_function_format_writes (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_format_writes_pkg::*;
    if (Lane != 3'b101) $fatal(1, "expected 3'b101 for Lane, got %h", Lane);
    if (Conv != 4'b0110) $fatal(1, "expected 4'b0110 for Conv, got %h", Conv);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= 32'({Lane, Conv});
    end
    always_ff @(posedge clk) runtime_o <= 32'(get_lane_int_formats(x[2:0], x[4:3])) ^ 32'(get_conv_lane_formats(x[6:5]));
endmodule
