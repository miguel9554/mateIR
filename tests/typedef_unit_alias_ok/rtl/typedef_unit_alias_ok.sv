typedef logic [7:0] unit_byte_t;
typedef unit_byte_t unit_alias_t;
typedef enum logic {UnitOff, UnitOn} unit_state_t;
typedef unit_state_t unit_state_alias_t;
typedef struct packed {
    unit_alias_t data;
    unit_state_alias_t state;
} unit_word_t;
typedef unit_word_t unit_word_alias_t;

module typedef_unit_alias_ok (
    input logic clk,
    input logic rst_n,
    input logic [7:0] a,
    input logic [7:0] b,
    output logic [7:0] q_1,
    output logic [7:0] q_2
);
    logic [3:0] narrow;
    logic [7:0] wide;
    unit_alias_t port_value;
    unit_word_alias_t word_value;

    typedef_unit_alias_child #(.Width(4)) u_narrow (.data(a[3:0]), .result(narrow));
    typedef_unit_alias_child #(.Width(8)) u_wide (.data(b), .result(wide));
    typedef_unit_alias_port u_port (.data(wide), .result(port_value));

    always_comb begin
        word_value.data = port_value;
        word_value.state = UnitOn;
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            q_1 <= '0;
            q_2 <= '0;
        end else begin
            q_1 <= {4'b0, narrow};
            q_2 <= word_value.state == UnitOn ? word_value.data : '0;
        end
    end
endmodule

module typedef_unit_alias_child #(
    parameter int Width = 8
) (
    input logic [Width-1:0] data,
    output logic [Width-1:0] result
);
    typedef logic [Width-1:0] vector_t;
    typedef vector_t alias_t;
    alias_t value;
    assign value = data;
    assign result = ~value;
endmodule

module typedef_unit_alias_port (
    input unit_alias_t data,
    output unit_alias_t result
);
    assign result = data ^ 8'h5A;
endmodule
