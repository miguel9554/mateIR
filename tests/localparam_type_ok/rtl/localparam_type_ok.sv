package localparam_type_test_pkg;
    localparam int N = 8;
    localparam type byte_t = logic [N-1:0];
    localparam int ByteBits = $bits(byte_t);
    localparam type packet_t = struct packed {
        logic [ByteBits-1:0] data;
    };
    localparam type packet_alias_t = packet_t;
endpackage

module localparam_type_child #(
    parameter int Width = 8
) (
    input logic [Width-1:0] data,
    output logic [Width-1:0] result
);
    localparam type payload_t = logic [Width-1:0], payload_alias_t = payload_t;
    localparam int PayloadBits = $bits(payload_alias_t);
    localparam type bundle_t = struct packed {
        logic [PayloadBits-1:0] data;
    };
    bundle_t value;
    assign value.data = ~data;
    assign result = value.data;
endmodule

module localparam_type_ok (
    input logic clk,
    input logic rst_n,
    input logic [7:0] a,
    input logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    localparam_type_test_pkg::packet_alias_t packet_value;
    logic [3:0] narrow;
    logic [7:0] wide;
    localparam_type_child #(.Width(4)) u_narrow (.data(a[3:0]), .result(narrow));
    localparam_type_child #(.Width(8)) u_wide (.data(b), .result(wide));
    assign packet_value.data = wide;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            q_1 <= '0;
            q_2 <= '0;
        end else begin
            q_1 <= {a[7:4], narrow};
            q_2 <= packet_value.data;
        end
    end
endmodule
