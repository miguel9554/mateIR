module const_function_named (
    input logic clk, rst_n,
    output logic [15:0] q_constant, q_call,
    output logic [1:0] q_x
);
    function automatic logic [15:0] f(input logic [3:0] a,
                                      input logic [3:0] b = 4'd0,
                                      input logic [3:0] c = 4'd0);
        return {a, b, c, 3'b000, (b inside {[4'd2:4'd5], 4'd9})};
    endfunction

    function automatic logic x_argument(input logic value);
        return value | 1'b1;
    endfunction

    function automatic logic x_default(input logic value);
        case (value)
            1'b0: return 1'b1;
            default: return 'x;
        endcase
    endfunction

    localparam logic [15:0] K = f(4'd1, .c(4'd7), .b(4'd5));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q_constant <= '0;
        else q_constant <= K;

    always_ff @(posedge clk) q_call <= f(4'd9, .c(4'd2), .b(4'd7));
    always_ff @(posedge clk) q_x <= {x_argument('x), x_default(1'b0)};
endmodule
