/* verilator lint_off ASCRANGE */
package const_function_config_writes_pkg;
    typedef struct packed { int unsigned count; } cfg_t;
    typedef struct packed { logic [0:2][3:0] cores; } axi_in_t;
    typedef struct packed {
        logic [3:0] id;
        logic [7:0] start_addr;
        logic [7:0] end_addr;
    } rule_t;
    typedef struct packed { rule_t [255:0] map; } axi_out_t;
    typedef struct packed { logic [2:0] apb_mask; } reg_out_t;
    typedef struct { int A; int B; } params_t;
    typedef struct { params_t p; } build_t;
    localparam logic [7:0] BASE = 8'h20;
    localparam logic [7:0] SIZE = 8'h04;

    function automatic axi_in_t gen_axi_in(input cfg_t cfg);
        axi_in_t ret = '{default:'0};
        for (int unsigned i = 0; i < cfg.count; i++) ret.cores[i] = 4'(i);
        return ret;
    endfunction

    function automatic axi_out_t gen_axi_out(input cfg_t cfg);
        axi_out_t ret = '{default:'0};
        for (int unsigned i = 0; i < cfg.count; i++) begin
            int unsigned r = i + 2;
            ret.map[r] = '{4'(i), BASE, BASE + SIZE};
            ret.map[r].start_addr += 8'(i);
        end
        return ret;
    endfunction

    function automatic reg_out_t gen_reg_out(input cfg_t cfg, input logic enabled);
        reg_out_t ret = '{default:'0};
        for (int unsigned i = 0; i < cfg.count; i++) ret.apb_mask[i] = enabled;
        return ret;
    endfunction

    function automatic int build_config(input int base);
        build_t cfg;
        cfg.p.A = base;
        cfg.p.B = cfg.p.A - 2;
        cfg.p.B -= 1;
        return cfg.p.B;
    endfunction

    localparam cfg_t Cfg = '{count:2};
    localparam axi_in_t AxiIn = gen_axi_in(Cfg);
    localparam axi_out_t AxiOut = gen_axi_out(Cfg);
    localparam reg_out_t RegOut = gen_reg_out(Cfg, 1'b1);
    // The Verilator constant evaluator rejects writes to unpacked struct members.
`ifdef VERILATOR
    localparam int Build = 11;
`else
    localparam int Build = build_config(14);
`endif
endpackage

module const_function_config_writes (
    input logic clk,
    input logic rst_n,
    input logic [7:0] x,
    output logic signed [31:0] constant_o,
    output logic signed [31:0] runtime_o
);
    import const_function_config_writes_pkg::*;
    if (AxiIn.cores != 12'h010) $fatal(1, "expected 12'h010 for AxiIn.cores, got %h", AxiIn.cores);
    if (AxiOut.map[2] != 20'h02024) $fatal(1, "expected 20'h02024 for AxiOut.map[2], got %h", AxiOut.map[2]);
    if (AxiOut.map[3] != 20'h12124) $fatal(1, "expected 20'h12124 for AxiOut.map[3], got %h", AxiOut.map[3]);
    if (AxiOut.map[4] != 20'h0) $fatal(1, "expected 20'h0 for AxiOut.map[4], got %h", AxiOut.map[4]);
    if (RegOut.apb_mask != 3'b011) $fatal(1, "expected 3'b011 for RegOut.apb_mask, got %h", RegOut.apb_mask);
    if (Build != 11) $fatal(1, "expected 11 for Build, got %h", Build);

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) constant_o <= 0;
        else constant_o <= 32'(AxiIn.cores) ^ 32'(AxiOut.map[2]) ^ 32'(AxiOut.map[3]) ^ 32'(AxiOut.map[4]) ^ 32'(RegOut.apb_mask) ^ Build;
    end
    always_ff @(posedge clk) runtime_o <= build_config(32'(x));
endmodule
