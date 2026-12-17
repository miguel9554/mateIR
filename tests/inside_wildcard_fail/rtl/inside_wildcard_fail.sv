module inside_wildcard_fail (
    input wire clk,
    input wire rst_n,
    input logic [3:0] d,
    output logic q
);
    always_ff @(posedge clk)
        q <= d inside {'x};
endmodule
