package ext_struct_pkg;

  typedef struct packed {
    logic       test;
    logic       cfg_en;
    logic [3:0] cfg;
  } cfg_t;

  // Nested packed struct, the prim_ram_1p ram_1p_cfg_t shape.
  typedef struct packed {
    cfg_t ram_cfg;
    cfg_t rf_cfg;
  } cfg2_t;

  typedef struct packed {
    logic       done;
    logic [2:0] code;
    logic [1:0] tag;
  } rsp_t;

endpackage
