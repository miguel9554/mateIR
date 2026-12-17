// A block-local shadows a module signal of the same name: writes to it are not writes to the module signal.
module lifetime_shadow_ok (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] a,
    input  logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2,
    output logic [7:0] q_3
);
    logic [7:0] t;
    assign t = b;
    function automatic logic [7:0] f(input logic [7:0] v);
        begin
            logic [7:0] t;
            t = v;
            return t + 8'd1;
        end
    endfunction
    logic [7:0] y, z, w;
    always_comb begin
        y = t;                 // module t
        begin
            logic [7:0] t;     // shadows module t
            t = a;
            z = t + 8'd1;
        end
        w = f(a) ^ t;          // module t again after the function's nested local t
    end
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= '0;
            q_2 <= '0;
            q_3 <= '0;
        end else begin
            q_1 <= y;
            q_2 <= z;
            q_3 <= w;
        end
endmodule
