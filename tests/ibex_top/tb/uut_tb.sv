// Simple-system style TB for ibex_top: RAM at 0x100000 (1 MB), sim_ctrl at
// 0x20000, timer at 0x30000 (see external/ibex/examples/simple_system).
// Plusargs: +PROG=<vmem> (default hello_test, relative to work/verilator),
//           +MAX_CYCLES=<n> watchdog (default 70000).
module uut_tb
    import ibex_pkg::*;
(
    uut_if.master _if
);

localparam logic [31:0] RAM_BASE   = 32'h0010_0000;
localparam logic [31:0] CTRL_BASE  = 32'h0002_0000;
localparam logic [31:0] TIMER_BASE = 32'h0003_0000;

logic [31:0] mem [0:262143];
string       prog;
string       inst_name;
bit          quiet;      // only the RTL instance prints program text
longint unsigned max_cycles;

// Clock: 10 ns period
initial begin
    _if.clk_i = 1'b0;
    forever #5ns _if.clk_i = ~_if.clk_i;
end

// Reset: explicit unasserted->asserted edge, released after ~13 cycles
initial begin
    _if.rst_ni = 1'b1;
    #1ns;
    _if.rst_ni = 1'b0;
    #130ns;
    @(negedge _if.clk_i);
    _if.rst_ni = 1'b1;
end

// Static inputs
initial _if.test_en_i             = 1'b0;
initial _if.scan_rst_ni           = 1'b1;
initial _if.ram_cfg_icache_tag_i  = prim_ram_1p_pkg::RAM_1P_CFG_DEFAULT;
initial _if.ram_cfg_icache_data_i = prim_ram_1p_pkg::RAM_1P_CFG_DEFAULT;
initial _if.hart_id_i             = 32'h0;
initial _if.boot_addr_i           = RAM_BASE;
initial _if.fetch_enable_i        = IbexMuBiOn;
initial _if.scramble_key_valid_i  = 1'b0;
initial _if.scramble_key_i        = '0;
initial _if.scramble_nonce_i      = '0;
initial _if.debug_req_i           = 1'b0;
initial _if.irq_software_i        = 1'b0;
initial _if.irq_external_i        = 1'b0;
initial _if.irq_fast_i            = 15'h0;
initial _if.irq_nm_i              = 1'b0;
initial _if.instr_err_i           = 1'b0;
initial _if.data_err_i            = 1'b0;
initial _if.instr_rdata_intg_i    = 7'h0;
initial _if.data_rdata_intg_i     = 7'h0;

// Program load
initial begin
    inst_name = $sformatf("%m");
    quiet = 1'b0;
    for (int i = 0; i + 6 <= inst_name.len(); i++)
        if (inst_name.substr(i, i + 5) == "dpi_tb") quiet = 1'b1;
    // Only mute when the RTL-side twin exists to do the printing.
    if (!tb.INCLUDE_SOURCE_RTL) quiet = 1'b0;
    for (int i = 0; i < 262144; i++) mem[i] = 32'h0;
    prog = "../../sw/hello_test.vmem";
    void'($value$plusargs("PROG=%s", prog));
    if (!$value$plusargs("MAX_CYCLES=%d", max_cycles)) max_cycles = 70000;
    $readmemh(prog, mem);
end

// Grant is registered: gnt rises the cycle after req is seen and drops after
// one cycle. The request is accepted (and its address/data sampled) at the
// edge where req && gnt, i.e. the address presented while waiting for gnt.
wire igrant = _if.instr_req_o & _if.instr_gnt_i;
wire dgrant = _if.data_req_o  & _if.data_gnt_i;

// Bus / device state
logic [63:0] mtime, mtimecmp;
logic        timer_int;
logic [2:0]  halt_cnt;
longint unsigned cycles;

initial begin
    _if.instr_gnt_i    = 1'b0;
    _if.data_gnt_i     = 1'b0;
    _if.instr_rvalid_i = 1'b0;
    _if.instr_rdata_i  = 32'h0;
    _if.data_rvalid_i  = 1'b0;
    _if.data_rdata_i   = 32'h0;
    _if.irq_timer_i    = 1'b0;
    mtime = 64'h0; mtimecmp = 64'h0; timer_int = 1'b0; halt_cnt = 3'h0; cycles = 0;
end

wire [31:0] iaddr = _if.instr_addr_o;
wire [31:0] daddr = _if.data_addr_o;
wire        d_ram   = (daddr & 32'hFFF0_0000) == RAM_BASE;
wire        d_ctrl  = (daddr & 32'hFFFF_FC00) == CTRL_BASE;
wire        d_timer = (daddr & 32'hFFFF_FC00) == TIMER_BASE;

always @(posedge _if.clk_i) begin
    if (!_if.rst_ni) begin
        _if.instr_gnt_i    <= 1'b0;
        _if.data_gnt_i     <= 1'b0;
        _if.instr_rvalid_i <= 1'b0;
        _if.instr_rdata_i  <= 32'h0;
        _if.data_rvalid_i  <= 1'b0;
        _if.data_rdata_i   <= 32'h0;
        _if.irq_timer_i    <= 1'b0;
        mtime     <= 64'h0;
        mtimecmp  <= 64'h0;
        timer_int <= 1'b0;
        halt_cnt  <= 3'h0;
        cycles    <= 0;
    end else begin
        cycles <= cycles + 1;
        if (cycles >= max_cycles) begin
            $display("IBEX_TIMEOUT");
            $finish;
        end

        // Instruction port
        _if.instr_gnt_i    <= _if.instr_req_o & ~_if.instr_gnt_i;
        _if.instr_rvalid_i <= igrant;
        if (igrant)
            _if.instr_rdata_i <= ((iaddr & 32'hFFF0_0000) == RAM_BASE) ? mem[iaddr[19:2]] : 32'h0;

        // Data port
        _if.data_gnt_i    <= _if.data_req_o & ~_if.data_gnt_i;
        _if.data_rvalid_i <= dgrant;
        if (dgrant) begin
            _if.data_rdata_i <= 32'h0;
            if (d_ram) begin
                if (_if.data_we_o) begin
                    for (int b = 0; b < 4; b++)
                        if (_if.data_be_o[b]) mem[daddr[19:2]][b*8 +: 8] <= _if.data_wdata_o[b*8 +: 8];
                end else begin
                    _if.data_rdata_i <= mem[daddr[19:2]];
                end
            end else if (d_ctrl) begin
                if (_if.data_we_o && daddr[9:2] == 8'h0 && _if.data_be_o[0] && !quiet)
                    $write("%c", _if.data_wdata_o[7:0]);
                if (_if.data_we_o && daddr[9:2] == 8'h2 && _if.data_be_o[0]
                    && _if.data_wdata_o[0] && halt_cnt == 3'h0) begin
                    if (!quiet) $write("\nIBEX_HALT\n");
                    halt_cnt <= 3'h1;
                end
            end else if (d_timer && !_if.data_we_o) begin
                case (daddr[9:0])
                    10'h0:   _if.data_rdata_i <= mtime[31:0];
                    10'h4:   _if.data_rdata_i <= mtime[63:32];
                    10'h8:   _if.data_rdata_i <= mtimecmp[31:0];
                    10'hC:   _if.data_rdata_i <= mtimecmp[63:32];
                    default: _if.data_rdata_i <= 32'h0;
                endcase
            end
        end

        // Timer
        mtime <= mtime + 64'd1;
        if (dgrant && d_timer && _if.data_we_o) begin
            for (int b = 0; b < 4; b++) if (_if.data_be_o[b]) begin
                case (daddr[9:0])
                    10'h0:   mtime[b*8 +: 8]       <= _if.data_wdata_o[b*8 +: 8];
                    10'h4:   mtime[32 + b*8 +: 8]  <= _if.data_wdata_o[b*8 +: 8];
                    10'h8:   mtimecmp[b*8 +: 8]    <= _if.data_wdata_o[b*8 +: 8];
                    10'hC:   mtimecmp[32 + b*8 +: 8] <= _if.data_wdata_o[b*8 +: 8];
                    default: ;
                endcase
            end
        end
        if (dgrant && d_timer && _if.data_we_o && (daddr[9:0] == 10'h8 || daddr[9:0] == 10'hC))
            timer_int <= 1'b0;
        else
            timer_int <= (mtime >= mtimecmp) | timer_int;
        _if.irq_timer_i <= (dgrant && d_timer && _if.data_we_o
                            && (daddr[9:0] == 10'h8 || daddr[9:0] == 10'hC)) ? 1'b0
                           : ((mtime >= mtimecmp) | timer_int);

        // Halt countdown
        if (halt_cnt != 3'h0) begin
            halt_cnt <= halt_cnt + 3'h1;
            if (halt_cnt >= 3'h3) $finish;
        end
    end
end

endmodule
