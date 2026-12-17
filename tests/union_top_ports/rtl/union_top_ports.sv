module union_top_ports(
    input logic clk, rst_n,
    input union_top_ports_pkg::narrow_t narrow_i,
    input union_top_ports_pkg::record_t record_i,
    input union_top_ports_pkg::wide_t wide_i,
    input union_top_ports_pkg::narrow_t [1:0] pair_i,
    output union_top_ports_pkg::narrow_t narrow_o,
    output union_top_ports_pkg::record_t record_o,
    output union_top_ports_pkg::wide_t wide_o,
    output union_top_ports_pkg::narrow_t [1:0] pair_o
);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            narrow_o <= '0;
            record_o <= '0;
        end else begin
            narrow_o.raw <= {narrow_i.raw[0], narrow_i.raw[12:1]};
            record_o <= record_i;
        end
    end

    always_ff @(posedge clk) begin
        wide_o.raw <= {wide_i.halves[0], wide_i.halves[1]};
        pair_o <= {pair_i[0].raw, pair_i[1].raw};
    end
endmodule
