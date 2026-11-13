module case_const_select_error_fail #(
    parameter int Z = 0
) (
    input  logic [1:0] a,
    output logic [1:0] b
);
    always_comb begin
        case (4 / Z)
            1:       b = a;
            default: b = ~a;
        endcase
    end
endmodule
