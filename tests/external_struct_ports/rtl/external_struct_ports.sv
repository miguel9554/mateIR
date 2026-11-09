module external_struct_ports
  import ext_struct_pkg::*;
(
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [7:0] din,
    output logic       done_q,
    output logic [2:0] code_q,
    output logic [1:0] tag_q,
    output logic [5:0] mix_q
);

  cfg2_t cfg_q;
  logic [3:0] d_q;
  rsp_t rsp;

  // Async-reset flops drive the external module's struct input field by field.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      cfg_q <= '0;
      d_q   <= '0;
    end else begin
      cfg_q.ram_cfg.test   <= din[0];
      cfg_q.ram_cfg.cfg_en <= din[1] ^ din[7];
      cfg_q.ram_cfg.cfg    <= din[5:2];
      cfg_q.rf_cfg.test    <= din[6];
      cfg_q.rf_cfg.cfg_en  <= din[7];
      cfg_q.rf_cfg.cfg     <= din[3:0] ^ din[7:4];
      d_q                  <= din[7:4];
    end
  end

  ext_box u_box (
      .clk  (clk),
      .cfg_i(cfg_q),
      .d    (d_q),
      .rsp_o(rsp)
  );

  // Flops without reset read the external struct output field by field.
  always_ff @(posedge clk) begin
    done_q <= rsp.done;
    code_q <= rsp.code;
    tag_q  <= rsp.tag;
    mix_q  <= rsp ^ {cfg_q.rf_cfg};
  end

endmodule
