// A local declaration hides a wildcard-imported name of the same name (IEEE 1800-2023 26.3):
// the local localparam S and the local typedef T win over the package's.
module import_local_hides_wildcard (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y,
    output wire [7:0] w
);
    import import_local_hides_wildcard_p::*;
    localparam logic [7:0] S = 8'd50;
    typedef struct packed { logic [7:0] v; } T;
    T t;
    assign t.v = a;
    assign y = a + S;
    assign w = t.v;
endmodule
