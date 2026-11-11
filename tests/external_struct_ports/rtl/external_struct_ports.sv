module external_struct_ports
  import ext_struct_pkg::*;
(
    input  wire        clk,
    input  wire        rst_n,
    input  wire  [7:0] din,
    output logic       done_q,
    output logic [2:0] code_q,
    output logic [1:0] tag_q,
    output logic [5:0] mix_q,
    output logic [5:0] arr1_q,
    output logic [5:0] arr0_q
);

  cfg2_t cfg_q;
  logic [3:0] d_q;
  rsp_t rsp;
  rsp_t [1:0] arr_c;
  rsp_t [1:0] arr_r;

  // Async-reset flops drive the external module's struct input field by field.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      cfg_q <= '0;
      d_q   <= '0;
      arr_c <= '0;
    end else begin
      cfg_q.ram_cfg.test   <= din[0];
      cfg_q.ram_cfg.cfg_en <= din[1] ^ din[7];
      cfg_q.ram_cfg.cfg    <= din[5:2];
      cfg_q.rf_cfg.test    <= din[6];
      cfg_q.rf_cfg.cfg_en  <= din[7];
      cfg_q.rf_cfg.cfg     <= din[3:0] ^ din[7:4];
      d_q                  <= din[7:4];
      arr_c[1]             <= din[5:0];
      arr_c[0]             <= {din[0], din[7:3]} ^ din[6:1];
    end
  end

  ext_box u_box (
      .clk  (clk),
      .cfg_i(cfg_q),
      .d    (d_q),
      .rsp_o(rsp),
      .arr_i(arr_c),
      .arr_o(arr_r)
  );

  // Flops without reset read the external struct output field by field.
  always_ff @(posedge clk) begin
    done_q <= rsp.done;
    code_q <= rsp.code;
    tag_q  <= rsp.tag;
    mix_q  <= rsp ^ {cfg_q.rf_cfg};
    arr1_q <= arr_r[1];
    arr0_q <= arr_r[0];
  end

endmodule
