module ansi_port_inherit (
    input wire clk,
    input wire rst_n,
    input wire [3:0] a, b,
    input logic [3:0] c, [7:0] d,
    output logic [3:0] y, z,
    output logic [7:0] w
);
    // y, z, w are registered; w has no async reset on its second stage
    logic [7:0] w_pre;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y <= 4'd0;
            z <= 4'd0;
        end else begin
            y <= a & b;
            z <= a ^ c;
        end
    end

    always_ff @(posedge clk) begin
        w_pre <= d + {4'd0, b};
        w <= w_pre ^ {c, a};
    end
endmodule
