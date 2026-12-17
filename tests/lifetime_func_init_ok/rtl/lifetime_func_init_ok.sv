// Variable initializers in a function body are applied on every call (automatic, IEEE 1800-2023 6.21).
module lifetime_func_init_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    function automatic logic [7:0] f_auto(input logic [7:0] v);
        automatic int x = 5;
        x = x + 32'(v);
        return x[7:0];
    endfunction
    function automatic logic [7:0] f_plain(input logic [7:0] v);
        logic [7:0] x = 8'd3;
        x = x ^ v;
        return x;
    endfunction
    // The initializer supplies the bits the body does not write.
    function automatic logic [7:0] f_part(input logic [7:0] v);
        logic [7:0] t = v;
        t[3:0] = 4'h0;
        return t;
    endfunction
    logic [7:0] y1, y2, y3;
    always_comb begin
        y1 = f_auto(a) + f_auto(b);
        y2 = f_plain(a) ^ f_plain(b);
        y3 = f_part(a) | f_part(b);
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 8'h00;
            q_2 <= 8'h00;
            q_3 <= 8'h00;
        end else begin
            q_1 <= y1;
            q_2 <= y2;
            q_3 <= y3;
        end
endmodule
