/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
// Selects on integer atoms (int, byte, shortint, longint), read and write.
module int_atom_select (
    input wire clk,
    input wire rst_n,
    input wire [63:0] in,
    input wire [5:0] k,
    output reg [63:0] r_rd,
    output reg [63:0] r_wr,
    output reg [63:0] r_free
);
    int iv;
    byte bv;
    shortint sv;
    longint lv;
    int iw;
    byte bw;
    shortint sw;
    longint lw;
    logic [63:0] rd;
    logic [63:0] wr;

    always_comb begin
        iv = in[31:0];
        bv = in[39:32];
        sv = in[55:40];
        lv = in;
        rd = {iv[3], iv[k[4:0]], bv[5], bv[k[2:0]], sv[9], sv[k[3:0]], lv[40], lv[k],
              iv[7:4], bv[3:1], sv[11:8], lv[35:32], iv[{2'b0,k[3:0]} +: 4], lv[{2'b0,k[3:0]} +: 3]};
        iw = in[31:0];
        iw[15:8] = in[47:40];
        iw[3] = in[32];
        iw[k[4:0]] = in[33];
        bw = in[39:32];
        bw[2] = in[40];
        bw[k[2:0]] = in[41];
        sw = in[55:40];
        sw[9] = in[56];
        sw[k[3:0]] = in[57];
        lw = in;
        lw[23:16] = in[7:0];
        lw[40] = in[58];
        lw[k] = in[59];
        wr = {iw[31:0], bw[7:0], sw[15:8], lw[63:56], sw[7:0]} ^ {lw[7:0], lw[23:16], 48'd0};
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_rd <= 64'd0;
            r_wr <= 64'd0;
        end else begin
            r_rd <= rd;
            r_wr <= wr;
        end
    end

    always_ff @(posedge clk) begin
        r_free <= rd ^ wr;
    end
endmodule
