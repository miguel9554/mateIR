module flop_slices_multi_block (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [3:0]  en,
    input  wire [31:0] d,
    output reg  [15:0] qa,
    output reg  [15:0] qb,
    output reg  [19:0] qc,
    output reg  [15:0] r_mix,
    output reg  [15:0] qd
);
    // Two blocks, same async reset, different reset values per slice.
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) qa[7:0] <= 8'hA5;
        else if (en[0]) qa[7:0] <= d[7:0];
    end
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) qa[15:8] <= 8'h3C;
        else if (en[1]) qa[15:8] <= d[15:8];
    end

    // No reset: one block with an if, one unconditional block.
    always @(posedge clk) begin
        if (en[2]) qb[7:0] <= d[23:16];
    end
    always @(posedge clk) begin
        qb[15:8] <= d[31:24];
    end

    // Reset: a block writing two separate slices, another writing the middle.
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            qc[3:0]   <= 4'h9;
            qc[19:16] <= 4'h6;
        end else begin
            if (en[3]) qc[3:0] <= d[3:0];
            qc[19:16] <= d[19:16] ^ {4{en[0]}};
        end
    end
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) qc[15:4] <= 12'hF0F;
        else if (en[0] ^ en[3]) qc[15:4] <= d[27:16];
    end

    // Whole and sliced reads of the multi-block flops.
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) r_mix <= 16'h0;
        else r_mix <= qa ^ {qb[7:0], qb[15:8]} ^ {qc[19:16], qc[11:0]};
    end

    // No-reset flop with bits [15:12] written by no block: they hold the
    // initial value (0) forever. (A reset flop with unwritten bits is
    // rejected by flop_resolve: "reset CONCAT input is not a MUX".)
    always @(posedge clk) begin
        if (en[1]) qd[7:0] <= d[7:0];
    end
    always @(posedge clk) begin
        qd[11:8] <= d[11:8];
    end
endmodule
