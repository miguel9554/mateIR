module gen_local_shadow_partial (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [3:0] x,
    output reg  [3:0] q_t,
    output reg  [3:0] q_g
);
    logic [3:0] t;
    logic [3:0] og;

    // module-level `t`: partially driven, its run state outlives the block
    always_comb begin
        t[1:0] = x[1:0];
        t[3:2] = x[3:2] ^ 2'b10;
    end

    generate
        if (1) begin : g
            logic [3:0] t;  // shadows the module's t; partially driven the same way
            always_comb begin
                t[3:2] = ~x[3:2];
                t[1:0] = x[1:0] ^ 2'b01;
            end
            assign og = t ^ 4'h3;
        end
    endgenerate

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            q_t <= 4'h0;
            q_g <= 4'h0;
        end else begin
            q_t <= t;
            q_g <= og;
        end
endmodule
