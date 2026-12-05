module external_clock_top_source_static (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    input  logic d,
    input  logic dg,
    output logic q,
    output logic qg
);
    logic en_q;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            en_q <= 1'b0;
            q    <= 1'b0;
        end else begin
            en_q <= en;
            q    <= d;
        end
    end

    gated_wrap w (.c(clk), .r(rst_n), .en(en_q), .d(dg), .q(qg));
endmodule
