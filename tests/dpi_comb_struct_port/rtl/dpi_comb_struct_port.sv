typedef struct packed {
    logic [7:0] a;  // comb of din_a
    logic [7:0] b;  // comb of din_b
    logic [7:0] c;  // registered only
} sp_t;

module dpi_comb_struct_port (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [7:0] din_a,
    input  logic [7:0] din_b,
    input  logic [7:0] din_c,
    output sp_t        sp_o,
    output logic [7:0] other_o,
    output logic [7:0] reg_o
);
    logic [7:0] q;  // async reset
    logic [7:0] r;  // no async reset

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'h00;
        else        q <= q + 8'h03;
    end

    always_ff @(posedge clk) begin
        r <= r + din_c;
    end

    // Members of one struct port with different input supports.
    assign sp_o.a  = q ^ din_a;
    assign sp_o.b  = r + din_b;
    assign sp_o.c  = q;
    assign other_o = din_c ^ r;
    assign reg_o   = ~r;
endmodule
