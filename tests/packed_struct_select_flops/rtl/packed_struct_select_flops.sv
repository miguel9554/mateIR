typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
module packed_struct_select_flops (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [63:0] q,
    output logic [63:0] plain_q
);
    logic [63:0] o;
    w_t s, hold, two;
    n_t n;
    w_t arr [2];
    logic [1:0][7:0] v;
    w_t chain;
    w_t comb;
    logic [3:0] y, z;
    logic signed [1:0] narrow;

    assign narrow = d[1:0];

    // Flops written through packed selects.
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            s[4:0] <= '0;
            s[7:5] <= '0;
            n[7:0] <= '0;
            n[15:8] <= '0;
            for (int i = 0; i < 2; i++) begin
                arr[i][1:0] <= 2'b01;
                arr[i][7:2] <= '0;
            end
        end else begin
            s[4:0] <= d[4:0];
            if (d[31]) s[7:5] <= d[7:5];
            n[7:0] <= d[15:8];
            n[11:8] <= d[19:16];
            {n[15:14], n[13:12]} <= d[23:20];
            for (int i = 0; i < 2; i++) begin
                arr[i][1:0] <= d[24+2*i +: 2];
                arr[i][7:2] <= d[8*i +: 6];
            end
        end

    // A concatenation target wider than 32 bits, filled and sign-extended.
    logic [39:0] wide_a;
    logic [3:0] wide_b;
    logic [43:0] sext;
    always_ff @(posedge clk) begin
        if (d[30]) {wide_a, wide_b} <= '1;
        else {wide_a, wide_b} <= {d[11:0], d};
        /* verilator lint_off WIDTHEXPAND */
        {sext[43:4], sext[3:0]} <= narrow;
        /* verilator lint_on WIDTHEXPAND */
    end

    // Writes in branches with a default.
    always_comb begin
        hold = '0;
        if (d[0]) hold[5:2] = d[11:8];
        else if (d[1]) hold[7-:3] = d[14:12];
        v = d[15:0];
        if (d[2]) v[1][3:0] = d[19:16];
    end

    // Disjoint drivers in separate blocks.
    assign two[3:0] = d[3:0];
    always_comb two[7:4] = d[7:4];

    // Fields of one struct feeding each other are not a loop.
    assign chain.a = d[2:0];
    assign chain[1:0] = chain[6:5];
    assign chain[4:2] = {chain[1:0], chain[7]};

    always_comb begin
        comb.a = d[5:3];
        comb[4:2] = comb.a;
        comb[1:0] = comb[3:2];
    end

    // Plain and selected targets in a nested concatenation.
    always_comb {y, {z[3:2], z[1:0]}} = d[15:8];

    assign o = {s, n, arr[1], arr[0], hold, two, 8'b0}
             ^ 64'({v, chain, comb, y, z}) ^ {sext, 20'h0} ^ 64'({wide_a, wide_b});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
