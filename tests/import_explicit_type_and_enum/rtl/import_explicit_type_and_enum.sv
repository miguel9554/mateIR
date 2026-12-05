// Explicit import of a typedef and of an enum literal (importing the enum type
// does not import its literals; GREEN is imported by name).
module import_explicit_type_and_enum (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output wire [7:0] y,
    output wire       flag
);
    import import_explicit_type_and_enum_p::word_t;
    import import_explicit_type_and_enum_p::GREEN;
    word_t w;
    assign w = a + 8'd1;
    assign y = w;
    logic [1:0] g;
    assign g = GREEN;
    assign flag = (a[1:0] == g);
endmodule
