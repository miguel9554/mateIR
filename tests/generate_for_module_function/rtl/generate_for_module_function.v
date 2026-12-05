// Module-level function / task called from inside generate-for bodies.
module generate_for_module_function #(
    parameter bit USE_INV = 1
) (
    input wire clk,
    input wire rst_n,
    input wire [31:0] in,
    output reg [31:0] out_comb,
    output wire [31:0] out_assign,
    output reg [31:0] out_nested,
    output reg [31:0] out_task
);
    function automatic [7:0] inv(input [7:0] x);
        inv = ~x;
    endfunction

    function automatic [7:0] rot(input [7:0] x);
        rot = (x << 1) | (x >> 7);
    endfunction

    task automatic swap_nibbles(input [7:0] x, output [7:0] y);
        y = {x[3:0], x[7:4]};
    endtask

    wire [31:0] w_comb;
    wire [31:0] w_nested;
    wire [31:0] w_task;

    genvar i;
    generate
        for (i = 0; i < 4; i = i + 1) begin : g_lane
            reg [7:0] c;
            always_comb begin
                c = inv(in[8*i +: 8]);
            end
            assign w_comb[8*i +: 8] = c;
            assign out_assign[8*i +: 8] = rot(in[8*i +: 8]);

            if (USE_INV) begin : g_if
                assign w_nested[8*i +: 8] = inv(rot(in[8*i +: 8]));
            end else begin : g_else
                assign w_nested[8*i +: 8] = in[8*i +: 8];
            end

            reg [7:0] t;
            always_comb begin
                swap_nibbles(in[8*i +: 8], t);
            end
            assign w_task[8*i +: 8] = t;
        end
    endgenerate

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_comb <= 32'h0;
            out_nested <= 32'h0;
            out_task <= 32'h0;
        end else begin
            out_comb <= w_comb;
            out_nested <= w_nested;
            out_task <= w_task;
        end
    end
endmodule
