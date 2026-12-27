module structural_fold (
    input logic clk,
    input logic rst_n,
    input logic [3:0] b,
    input logic s,
    output logic [3:0] loop_o,
    output logic [1:0] pick_o,
    output logic case_o
);
    localparam int N = 4;

    function automatic logic pick(input logic [3:0] d, input int n);
        return n > 0 ? d[n-1] : 1'b0;
    endfunction

    function automatic logic select_case(input int n, input logic [3:0] d);
        case (n)
            0: select_case = d[0];
            2: select_case = d[2];
            default: select_case = d[3];
        endcase
    endfunction

    logic [3:0] next_loop;
    always_comb begin
        next_loop = '0;
        for (int k = 0; k < N; k++) begin
            if (k == 0 || b[k-1]) begin
                if (N inside {4, int'(s)})
                    next_loop[k] = s;
                if (0 && s)
                    next_loop[k] = b[k-1];
            end
        end
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) loop_o <= '0;
        else loop_o <= next_loop;
    end

    always_ff @(posedge clk) begin
        pick_o <= {pick(b, 2), pick(b, 0)};
        case_o <= select_case(2, b);
    end
endmodule
