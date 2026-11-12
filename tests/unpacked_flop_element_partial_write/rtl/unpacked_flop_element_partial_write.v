module unpacked_flop_element_partial_write (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [7:0]  en,
    input  logic [31:0] d_i,
    output logic [31:0] o_basic,
    output logic [31:0] o_ifelse,
    output logic [31:0] o_gen_rst,
    output logic [31:0] o_gen_norst,
    output logic [31:0] o_2d,
    output logic [31:0] o_whole
);
    // Static part-select write to one element inside an if, next to a
    // whole-element write on the other element.
    logic [31:0] bq [2];
    always_ff @(posedge clk) if (en[0]) bq[0][8+:8] <= d_i[15:8];
    always_ff @(posedge clk) if (en[1]) bq[1] <= d_i;
    assign o_basic = bq[0] ^ bq[1];

    // if/else where both branches write different slices of the same element.
    logic [31:0] iq [2];
    always_ff @(posedge clk) begin
        if (en[2]) iq[0][7:0] <= d_i[7:0];
        else       iq[0][23:16] <= d_i[23:16];
    end
    always_ff @(posedge clk) iq[1] <= d_i;
    assign o_ifelse = iq[0] ^ iq[1];

    // Nested generate loops writing q[i][j*W+:W] per beat, enable-gated.
    localparam int W = 8;
    logic [31:0] gq_r [2];
    logic [31:0] gq_n [2];
    for (genvar i = 0; i < 2; i++) begin : g_row
        for (genvar j = 0; j < 4; j++) begin : g_beat
            always_ff @(posedge clk) begin
                if (en[5 + i]) begin
                    gq_n[i][j*W+:W] <= d_i[(3-j)*W+:W];
                end
            end
        end
    end
    // Async-reset variant: whole-element reset, enable-gated slice write.
    // (Async reset applied to individual slices is a separate, unsupported
    // pattern.)
    for (genvar i = 0; i < 2; i++) begin : g_rrow
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
                gq_r[i] <= '0;
            end else if (en[3 + i]) begin
                gq_r[i][W+:W] <= d_i[W+:W] ^ 8'(i);
            end
        end
    end
    assign o_gen_rst   = gq_r[0] ^ gq_r[1];
    assign o_gen_norst = gq_n[0] ^ gq_n[1];

    // 2-D unpacked array, part-select on an element.
    logic [15:0] tq [2][2];
    always_ff @(posedge clk) begin
        if (en[7]) tq[1][0][4+:8] <= d_i[11:4];
        if (en[6]) tq[0][1][0+:4] <= d_i[3:0];
        tq[0][0] <= d_i[31:16];
        tq[1][1] <= d_i[15:0];
    end
    assign o_2d = {tq[0][0] ^ tq[0][1], tq[1][0] ^ tq[1][1]};

    // Control: whole-element writes only.
    logic [31:0] wq [2];
    always_ff @(posedge clk) begin
        if (en[0]) wq[0] <= d_i;
        wq[1] <= ~d_i;
    end
    assign o_whole = wq[0] ^ wq[1];
endmodule
