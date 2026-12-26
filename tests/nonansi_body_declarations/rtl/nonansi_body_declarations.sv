module nonansi_body_declarations (
    input logic clk, rst_n, d,
    output logic [7:0] q, q_plain
);
    nonansi_body_declarations_child u_child(
        .clk(clk), .rst_n(rst_n), .d(d), .q(q), .q_plain(q_plain)
    );
endmodule

module nonansi_body_declarations_child(clk, rst_n, d, q, q_plain);
    input clk, rst_n;
    input d;
    wire d;
    reg signed [7:0] q;
    output signed [7:0] q;
    output [7:0] q_plain;
    wire [7:0] q_plain = plain_register;
    wire incremented;
    reg [7:0] plain_register;
    nonansi_comb_declaration u_comb(.d(d), .y(incremented));

    if (1) begin : g
        always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) q <= '0;
            else q <= {7'b0, d};
    end
    always_ff @(posedge clk) plain_register <= {7'b0, incremented};
endmodule

module nonansi_comb_declaration(d, y);
    input d;
    output signed y;
    reg signed y;
    always @* y = ~d;
endmodule
