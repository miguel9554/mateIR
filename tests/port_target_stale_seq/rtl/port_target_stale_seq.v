/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
// Output-port select targets in a module that has always_ff and always @(posedge) blocks and
// no continuous assign. The instances sit before and after the blocks: an earlier sequential
// block must not make the port connection look like a flop write or a procedural block.
module psq_child #(parameter W = 1) (input wire [W-1:0] d, output wire [W-1:0] q);
    assign q = ~d;
endmodule

module port_target_stale_seq (
    input wire clk,
    input wire rst_n,
    input wire [31:0] in,
    output reg [7:0] o_v,
    output reg [7:0] o_w,
    output reg [7:0] o_c
);
    reg [31:0] r_in;
    reg [7:0] cnt;
    logic [7:0] v;
    logic [7:0] w;
    psq_child #(.W(4)) u0(.d(r_in[3:0]), .q(v[3:0]));

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) r_in <= 32'h0; else r_in <= in;
    always @(posedge clk)
        cnt <= cnt + r_in[7:0];

    psq_child #(.W(4)) u1(.d(r_in[7:4]), .q(v[7:4]));
    psq_child #(.W(4)) u2(.d(r_in[11:8]), .q(w[7:4]));
    psq_child #(.W(4)) u3(.d(r_in[15:12]), .q(w[3:0]));

    always @(posedge clk or negedge rst_n)
        if (!rst_n) begin o_v <= 0; o_w <= 0; end
        else begin o_v <= v; o_w <= w; end
    always @(posedge clk) o_c <= cnt;
endmodule
