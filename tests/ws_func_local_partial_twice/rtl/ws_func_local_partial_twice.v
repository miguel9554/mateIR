module ws_func_local_partial_twice (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    output reg  [3:0] q_1,
    output reg  [3:0] q_2,
    output reg  [3:0] q_3
);
    logic [3:0] o1;
    logic [3:0] o2;
    logic [3:0] o3;

    // The local `t` is written whole, then conditionally in part: the bits the partial write does
    // not cover keep the whole write's value, in every call.
    function automatic [3:0] f(input [3:0] v, input s);
        logic [3:0] t;
        t = v;
        if (s) t[1:0] = 2'b00;
        f = t;
    endfunction

    assign o1 = f(x, x[0]);
    assign o2 = f(~x, x[1]);

    always_comb begin
        o3 = f(x ^ 4'h5, x[2]) ^ f(x, x[3]);
    end

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_1 <= 4'h0;
            q_2 <= 4'h0;
        end else begin
            q_1 <= o1;
            q_2 <= o2;
        end

    always_ff @(posedge clk)
        q_3 <= o3;
endmodule
