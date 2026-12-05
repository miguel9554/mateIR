module const_if_branch_error_fail #(
    parameter int EN = 1
) (
    input  logic [7:0] a,
    output logic       b
);
    always_comb begin
        if (EN) b = a[9];
        else    b = a[10];
    end
endmodule
