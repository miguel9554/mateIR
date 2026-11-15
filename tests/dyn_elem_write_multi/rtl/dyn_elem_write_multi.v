/* verilator lint_off ASCRANGE */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off WIDTHEXPAND */
// Multi-bit dynamic element writes p[k] = x. Verilator wraps out-of-range dynamic write indices
// on zero-based power-of-two dimensions (and on indices >= 8 elsewhere), so those targets get
// in-range indices. Offset dimensions [5:2] receive kn in 0..9 and ki in -2..9: for those,
// the simulators ignore out-of-range writes there, as IEEE 1800 11.5.1 requires.
module dyn_elem_write_multi (
    input wire clk,
    input wire rst_n,
    input wire [63:0] in,
    input wire [3:0] kn,        // narrow index, 0..9: out of range for the 4-element [5:2] dim
    input wire signed [31:0] ki, // int index: may be negative or huge
    output reg [31:0] r_desc,
    output reg [31:0] r_asc,
    output reg [31:0] r_off,
    output reg [31:0] r_int,
    output reg [31:0] r_str,
    output reg [31:0] r_chain,
    output reg [31:0] r_free
);
    typedef struct packed {
        logic [7:0] a;
        logic [3:0][3:0] c;
        logic [7:0] b;
    } st_t;

    logic [3:0][7:0] desc;
    logic [0:3][7:0] asc;
    logic [5:2][7:0] off;
    logic [5:2][7:0] viaint;
    st_t s;
    logic [3:0][7:0] chain;
    logic [5:2][7:0] seqv;

    int k_i;
    assign k_i = ki;

    always_comb begin
        desc = in[31:0];
        desc[kn[1:0]] = in[39:32];
        asc = in[31:0];
        asc[kn[1:0]] = in[47:40];
        off = in[31:0];
        off[kn] = in[55:48];
        viaint = in[31:0];
        viaint[k_i] = in[63:56];
        s = in[31:0];
        s.c[kn[1:0]] = in[35:32];
        chain = in[31:0];
        chain[2][kn[2:0]] = in[40];
        chain[1][kn[2:0]] = in[41];
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            r_desc <= 32'd0;
            r_asc <= 32'd0;
            r_off <= 32'd0;
            r_int <= 32'd0;
            r_str <= 32'd0;
            r_chain <= 32'd0;
        end else begin
            r_desc <= desc;
            r_asc <= asc;
            r_off <= off;
            r_int <= viaint;
            r_str <= s;
            r_chain <= chain;
        end
    end

    always_ff @(posedge clk) begin
        seqv <= in[31:0];
        seqv[kn] <= in[39:32];
        r_free <= seqv;
    end
endmodule
