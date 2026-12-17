package case_inside_pkg;
    typedef enum logic [3:0] { START = 4'd2, FINISH = 4'd5 } limits_t;
    localparam logic [3:0] EXTRA = 4'd8;
endpackage

module case_inside (
    input logic clk, rst_n,
    input logic [7:0] d,
    output logic [1:0] comb_out, func_out, ff_out
);
    logic [1:0] decoded;

    function automatic logic [1:0] decode(input logic [3:0] x);
        unique case (x) inside
            [case_inside_pkg::START:case_inside_pkg::FINISH], case_inside_pkg::EXTRA: return 2'd1;
            4'd9, 4'd10: return 2'd2;
            default: return 2'd3;
        endcase
    endfunction

    if (1) begin : g_decode
        always_comb begin
            case (d[3:0]) inside
                [d[7:4]:4'd10], 4'd2: decoded = 2'd1;
                [4'd4:4'd12]: decoded = 2'd2;
                default: decoded = 2'd3;
            endcase
        end
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            comb_out <= 2'd0;
            func_out <= 2'd0;
        end else begin
            comb_out <= decoded;
            func_out <= decode(d[3:0]);
        end
    end

    always_ff @(posedge clk) begin
        priority case (4'd8) inside
            d[7:4], [d[3:0]:4'd10]: ff_out <= 2'd1;
            [4'd5:4'd12]: ff_out <= 2'd2;
            default: ff_out <= 2'd3;
        endcase
    end
endmodule
