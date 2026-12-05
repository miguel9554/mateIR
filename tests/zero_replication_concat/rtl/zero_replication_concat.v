module zero_replication_concat #(
    parameter W0 = 1,
    parameter W1 = 4
) (
    input  wire         clk,
    input  wire         rst_n,
    input  wire [3:0]   a,
    input  wire [3:0]   b,
    output reg  [W0-1:0] y0,
    output reg  [W1-1:0] y1,
    output reg  [W1:0] y2,
    output wire [W1-1:0] y3
);
    // W0-1 == 0: zero replication is ignored
    wire [W0-1:0] zero_case;
    assign zero_case = {{W0-1{1'b0}}, a[0] ^ b[0]};
    // W1-1 == 3: nonzero replication; operand is an expression
    wire [W1-1:0] nonzero_case;
    assign nonzero_case = {{W1-1{a[1] & b[1]}}, a[2]};
    // replication of a multi-part operand, with a zero replication in the operand list
    wire [W1:0] mixed_case;
    assign mixed_case = {{W0-1{a[3]}}, {2{a[0], b[3]}}, {W0-1{b[2]}}, a[1]};

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) y0 <= {W0{1'b0}};
        else        y0 <= zero_case;
    end

    always @(posedge clk) begin
        y1 <= nonzero_case;
        y2 <= mixed_case;
    end

    assign y3 = {{W1-W1{1'b1}}, y1 ^ a};
endmodule
