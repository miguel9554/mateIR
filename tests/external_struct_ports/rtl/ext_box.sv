// External (black-box) module with packed-struct ports. The initial block is
// a construct mate does not lower, so only the port list is extracted and
// the generated DPI wrapper instantiates this module for real. Every field
// feeds a different output bit, so a field wired to the wrong bit range of
// the packed port changes the outputs.
module ext_box
  import ext_struct_pkg::*;
(
    input  wire        clk,
    input  cfg2_t      cfg_i,
    input  wire  [3:0] d,
    output rsp_t       rsp_o,
    input  rsp_t [1:0] arr_i,
    output rsp_t [1:0] arr_o
);

  rsp_t rsp_q;
  initial rsp_q = '0;

  always @(posedge clk) begin
    rsp_q.done <= cfg_i.ram_cfg.test ^ cfg_i.rf_cfg.cfg_en;
    rsp_q.code <= cfg_i.ram_cfg.cfg[3:1] ^ {cfg_i.rf_cfg.test, cfg_i.ram_cfg.cfg_en, d[0]};
    rsp_q.tag  <= cfg_i.rf_cfg.cfg[1:0] ^ cfg_i.rf_cfg.cfg[3:2] ^ {cfg_i.ram_cfg.cfg[0], d[1]};
  end

  assign rsp_o = rsp_q;

  // Packed array of structs: element 1 mixes both input elements' fields, so
  // an element or field wired to the wrong bit range changes the outputs.
  rsp_t [1:0] arr_q;
  initial arr_q = '0;

  always @(posedge clk) begin
    arr_q[1].done <= arr_i[0].done ^ d[2];
    arr_q[1].code <= arr_i[0].code ^ arr_i[1].code;
    arr_q[1].tag  <= arr_i[1].tag ^ arr_i[0].tag;
    arr_q[0]      <= arr_i[1];
  end

  assign arr_o = arr_q;

endmodule
