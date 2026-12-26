module gen_nested_selector (
    input logic clk, rst_n, d,
    output logic q, q_plain
);
    localparam int SEL = 0;
    localparam int BEFORE = SEL;
    if (1) begin : g
        localparam int SEL = 1;
        localparam int AFTER = SEL;
        if (SEL) begin : h
            always_ff @(posedge clk or negedge rst_n) begin
                if (!rst_n) q <= 1'b0;
                else q <= d ^ 1'(BEFORE) ^ 1'(AFTER);
            end
        end
    end
    always_ff @(posedge clk) q_plain <= d;
endmodule
