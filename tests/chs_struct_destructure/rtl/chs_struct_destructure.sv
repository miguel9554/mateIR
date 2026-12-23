module chs_struct_destructure (
    input logic clk, rst_n,
    input logic [7:0] a, b, output logic [7:0] y, z
);
    typedef struct packed { logic [2:0] first; logic [4:0] last; } payload_t;
    payload_t data;
    logic [2:0] first;
    logic [4:0] last;
    wire [7:0] result = {last, first};

    assign data = {a[2:0], b[4:0]};
    assign {first, last} = data;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) y <= '0;
        else y <= result;
    end
    always_ff @(posedge clk) {z[2:0], z[7:3]} <= data;
endmodule
