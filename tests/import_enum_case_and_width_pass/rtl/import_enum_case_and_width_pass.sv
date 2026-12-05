// A member of an imported enum in a case item and in a declaration width.
package import_enum_case_and_width_pass_p;
    typedef enum logic [1:0] { RED, GREEN, BLUE } color_t;
endpackage

module import_enum_case_and_width_pass (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] a,
    output logic [7:0] y
);
    import import_enum_case_and_width_pass_p::*;
    logic [BLUE-1:0] t;
    assign t = a[BLUE-1:0];
    always_comb begin
        case (a[1:0])
            RED:     y = 8'd10;
            GREEN:   y = {6'd0, t};
            BLUE:    y = 8'd30;
            default: y = 8'd40;
        endcase
    end
endmodule
