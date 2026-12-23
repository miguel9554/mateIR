/* verilator lint_off ASCRANGE */
module chs_hw_queries (
    input logic clk, rst_n,
    input logic [7:0] a, output logic [23:0] y, output logic [83:0] z
);
    localparam int W = 128;
    typedef logic [4:10] ascending_t;
    typedef int integer_t;
    typedef enum int {ZERO} enum_t;
    typedef struct packed { int member; logic [2:0] tail; } packed_t;
    typedef struct packed { logic [3:0] x, z; } st;
    localparam int N = 1;
    int iv;
    logic scalar;
    packed_t packed_value;
    st [0:0] single_element;
    st [N-1:0] parameterized_element;
    logic [11:4] temporary;
    logic [23:0] result;
    always_comb begin
        result = {7'b0, a > 8'($clog2(W / 8)),
                  8'($high(temporary)), 8'($high(ascending_t))};
        temporary = a;
    end
    assign iv = 32'(a);
    assign scalar = a[0];
    assign packed_value = {iv, a[2:0]};
    assign single_element = a;
    assign parameterized_element = a;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) begin
        z <= {6'($high(int)), 6'($high(byte)), 6'($high(shortint)),
              6'($high(longint)), 6'($high(integer)), 6'($high(iv)),
              6'($high(scalar)), 6'($high(enum_t)), 6'($high(integer_t)),
              6'($high(packed_value)), 6'($high(packed_value.member)),
              6'($high(single_element)), 6'($high(parameterized_element)), 6'($high(time))};
    end
endmodule
