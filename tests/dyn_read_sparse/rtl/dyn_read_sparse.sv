// Dynamic reads lower to one sparse MUX on the self-determined index: one exact key per
// in-range index the index type can represent, X (zero in DPI) for every other value.
// Covers bit, packed element, [i +: w], [i -: w], unpacked arrays (non-power-of-two, offset
// and ascending ranges) and signed indices. The TB keeps every index and window in range.
module dyn_read_sparse (
    input  wire              clk,
    input  wire              rst_n,
    input  wire  [47:0]      in,
    input  wire  [2:0]       bi,     // bit index into v      [7:0]
    input  wire  [1:0]       ei,     // element of p          [3:0][7:0]
    input  wire  [4:0]       up,     // base of w[up +: 8]    [31:0] (0..24)
    input  wire  [4:0]       dn,     // base of w[dn -: 8]    [31:0] (7..31)
    input  wire  [3:0]       ai,     // base of a[ai +: 4]    [0:15] ascending (0..12)
    input  wire signed [3:0] si,     // signed bit index into s [3:-4] (-4..3)
    input  wire  [2:0]       ui,     // element of mem [2:7] (2..7)
    input  wire signed [2:0] us,     // element of smem [-3:2] (-3..2)
    output logic             y_bit,
    output logic [7:0]       y_elem,
    output logic [7:0]       y_up,
    output logic [7:0]       y_dn,
    output logic [3:0]       y_asc,
    output logic             y_sbit,
    output logic [7:0]       y_mem_q,
    output logic [7:0]       y_smem_q,
    output logic             y_bit63,
    output logic [7:0]       y_mem63,
    output logic [7:0]       y_smem64
);
    wire [7:0] v = in[7:0];
    wire [3:0][7:0] p = in[31:0];
    wire [31:0] w = in[47:16];
    /* verilator lint_off ASCRANGE */
    wire [0:15] a = in[15:0];
    /* verilator lint_on ASCRANGE */
    wire [3:-4] s = in[23:16];

    logic [7:0] mem [2:7];
    logic [7:0] smem [-3:2];
    always_comb begin
        for (int k = 2; k <= 7; k++) mem[k] = in[8*(k-2) +: 8] ^ 8'(k);
        for (int k = -3; k <= 2; k++) smem[k] = in[8*(k+3) +: 8] + 8'(k);
    end

    assign y_bit = v[bi];
    assign y_elem = p[ei];
    assign y_up = w[up +: 8];
    assign y_dn = w[dn -: 8];
    assign y_asc = a[ai +: 4];
    assign y_sbit = s[si];

    // Selectors as wide as the key arithmetic allows (width 63 unsigned, width 64 signed).
    wire [62:0] i63 = {60'b0, bi};
    wire [62:0] m63 = {60'b0, ui};
    wire signed [63:0] i64 = 64'(us);
    assign y_bit63 = v[i63];
    assign y_mem63 = mem[m63];
    assign y_smem64 = smem[i64];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            y_mem_q <= 8'h00;
            y_smem_q <= 8'h00;
        end else begin
            y_mem_q <= mem[ui];
            y_smem_q <= smem[us];
        end
    end
endmodule
