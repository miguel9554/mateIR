// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-default-array-member.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [3:0] b; logic [3:0] m [0:1];} s_t;
  localparam s_t C = '{b: 4'h7, default: 4'h3};
  logic [3:0] d;
  s_t v;
  initial begin
    d = 4'h3;
    v = '{b: 4'h7, default: d};
    #1;
    $display("got=%h expected=733733 (localparam, variable)", {C.b, C.m[0], C.m[1], v.b, v.m[0], v.m[1]});
    if ({C.b, C.m[0], C.m[1], v.b, v.m[0], v.m[1]} !== 24'h733733) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
