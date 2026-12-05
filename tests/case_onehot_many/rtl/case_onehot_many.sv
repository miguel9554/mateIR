// case (1'b1) with 30 branches (more than the old 26-bit table limit): one selector bit per
// branch. Plain: the first set bit wins, with and without a default. unique: exactly one bit set
// selects its branch (the RTL makes the vector one-hot), with and without a default; with a
// default no bit set selects it. The last block is a unique branch with two items that can be
// true together: the branch bit is their OR, so it is still one-hot.

module case_onehot_many (
    input  wire         clk,
    input  wire         rst_n,
    input  wire  [29:0] raw,
    input  wire  [4:0]  idx,
    input  wire  [3:0]  m,
    input  wire  [7:0]  d,
    output logic [7:0]  p_q,
    output logic [7:0]  pd_q,
    output logic [7:0]  u_q,
    output logic [7:0]  ud_q,
    output logic [7:0]  mi_q,
    output logic [7:0]  w_q
);
    logic [7:0] p, pd, u, ud, mi;
    logic [29:0] oh;      // one-hot, or zero when idx >= 30
    logic [29:0] oh_full; // always one-hot
    logic a, b, c, e;

    assign oh = 30'd1 << idx;
    assign oh_full = 30'd1 << (idx >= 5'd30 ? idx - 5'd2 : idx);

    // Plain, no default: seeded, so no bit set keeps the earlier value.
    always_comb begin
        p = d;
        case (1'b1)
            raw[0]: p = d + 8'd0;
            raw[1]: p = d + 8'd1;
            raw[2]: p = d + 8'd2;
            raw[3]: p = d + 8'd3;
            raw[4]: p = d + 8'd4;
            raw[5]: p = d + 8'd5;
            raw[6]: p = d + 8'd6;
            raw[7]: p = d + 8'd7;
            raw[8]: p = d + 8'd8;
            raw[9]: p = d + 8'd9;
            raw[10]: p = d + 8'd10;
            raw[11]: p = d + 8'd11;
            raw[12]: p = d + 8'd12;
            raw[13]: p = d + 8'd13;
            raw[14]: p = d + 8'd14;
            raw[15]: p = d + 8'd15;
            raw[16]: p = d + 8'd16;
            raw[17]: p = d + 8'd17;
            raw[18]: p = d + 8'd18;
            raw[19]: p = d + 8'd19;
            raw[20]: p = d + 8'd20;
            raw[21]: p = d + 8'd21;
            raw[22]: p = d + 8'd22;
            raw[23]: p = d + 8'd23;
            raw[24]: p = d + 8'd24;
            raw[25]: p = d + 8'd25;
            raw[26]: p = d + 8'd26;
            raw[27]: p = d + 8'd27;
            raw[28]: p = d + 8'd28;
            raw[29]: p = d + 8'd29;
        endcase
    end

    // Plain with a default.
    always_comb begin
        case (1'b1)
            raw[0]: pd = d ^ 8'd0;
            raw[1]: pd = d ^ 8'd1;
            raw[2]: pd = d ^ 8'd2;
            raw[3]: pd = d ^ 8'd3;
            raw[4]: pd = d ^ 8'd4;
            raw[5]: pd = d ^ 8'd5;
            raw[6]: pd = d ^ 8'd6;
            raw[7]: pd = d ^ 8'd7;
            raw[8]: pd = d ^ 8'd8;
            raw[9]: pd = d ^ 8'd9;
            raw[10]: pd = d ^ 8'd10;
            raw[11]: pd = d ^ 8'd11;
            raw[12]: pd = d ^ 8'd12;
            raw[13]: pd = d ^ 8'd13;
            raw[14]: pd = d ^ 8'd14;
            raw[15]: pd = d ^ 8'd15;
            raw[16]: pd = d ^ 8'd16;
            raw[17]: pd = d ^ 8'd17;
            raw[18]: pd = d ^ 8'd18;
            raw[19]: pd = d ^ 8'd19;
            raw[20]: pd = d ^ 8'd20;
            raw[21]: pd = d ^ 8'd21;
            raw[22]: pd = d ^ 8'd22;
            raw[23]: pd = d ^ 8'd23;
            raw[24]: pd = d ^ 8'd24;
            raw[25]: pd = d ^ 8'd25;
            raw[26]: pd = d ^ 8'd26;
            raw[27]: pd = d ^ 8'd27;
            raw[28]: pd = d ^ 8'd28;
            raw[29]: pd = d ^ 8'd29;
            default: pd = 8'hff;
        endcase
    end

    // unique, no default: always exactly one bit set.
    always_comb begin
        unique case (1'b1)
            oh_full[0]: u = d - 8'd0;
            oh_full[1]: u = d - 8'd1;
            oh_full[2]: u = d - 8'd2;
            oh_full[3]: u = d - 8'd3;
            oh_full[4]: u = d - 8'd4;
            oh_full[5]: u = d - 8'd5;
            oh_full[6]: u = d - 8'd6;
            oh_full[7]: u = d - 8'd7;
            oh_full[8]: u = d - 8'd8;
            oh_full[9]: u = d - 8'd9;
            oh_full[10]: u = d - 8'd10;
            oh_full[11]: u = d - 8'd11;
            oh_full[12]: u = d - 8'd12;
            oh_full[13]: u = d - 8'd13;
            oh_full[14]: u = d - 8'd14;
            oh_full[15]: u = d - 8'd15;
            oh_full[16]: u = d - 8'd16;
            oh_full[17]: u = d - 8'd17;
            oh_full[18]: u = d - 8'd18;
            oh_full[19]: u = d - 8'd19;
            oh_full[20]: u = d - 8'd20;
            oh_full[21]: u = d - 8'd21;
            oh_full[22]: u = d - 8'd22;
            oh_full[23]: u = d - 8'd23;
            oh_full[24]: u = d - 8'd24;
            oh_full[25]: u = d - 8'd25;
            oh_full[26]: u = d - 8'd26;
            oh_full[27]: u = d - 8'd27;
            oh_full[28]: u = d - 8'd28;
            oh_full[29]: u = d - 8'd29;
        endcase
    end

    // unique with a default: one bit set, or none (default).
    always_comb begin
        unique case (1'b1)
            oh[0]: ud = 8'd0;
            oh[1]: ud = 8'd1;
            oh[2]: ud = 8'd2;
            oh[3]: ud = 8'd3;
            oh[4]: ud = 8'd4;
            oh[5]: ud = 8'd5;
            oh[6]: ud = 8'd6;
            oh[7]: ud = 8'd7;
            oh[8]: ud = 8'd8;
            oh[9]: ud = 8'd9;
            oh[10]: ud = 8'd10;
            oh[11]: ud = 8'd11;
            oh[12]: ud = 8'd12;
            oh[13]: ud = 8'd13;
            oh[14]: ud = 8'd14;
            oh[15]: ud = 8'd15;
            oh[16]: ud = 8'd16;
            oh[17]: ud = 8'd17;
            oh[18]: ud = 8'd18;
            oh[19]: ud = 8'd19;
            oh[20]: ud = 8'd20;
            oh[21]: ud = 8'd21;
            oh[22]: ud = 8'd22;
            oh[23]: ud = 8'd23;
            oh[24]: ud = 8'd24;
            oh[25]: ud = 8'd25;
            oh[26]: ud = 8'd26;
            oh[27]: ud = 8'd27;
            oh[28]: ud = 8'd28;
            oh[29]: ud = 8'd29;
            default: ud = 8'h5a;
        endcase
    end

    // A unique branch with two items that may both be true; c and e are exclusive with them.
    assign a = m[0];
    assign b = m[1];
    assign c = !m[0] && !m[1] && m[2];
    assign e = !m[0] && !m[1] && !m[2] && m[3];
    always_comb begin
        unique case (1'b1)
            a, b:    mi = d;
            c:       mi = ~d;
            e:       mi = 8'h3c;
            default: mi = 8'h00;
        endcase
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            p_q <= 8'h00;
            pd_q <= 8'h00;
            u_q <= 8'h00;
            ud_q <= 8'h00;
            mi_q <= 8'h00;
        end else begin
            p_q <= p;
            pd_q <= pd;
            u_q <= u;
            ud_q <= ud;
            mi_q <= mi;
        end
    end

    always_ff @(posedge clk) w_q <= p ^ pd ^ u ^ ud ^ mi;
endmodule
