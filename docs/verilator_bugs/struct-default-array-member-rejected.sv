// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-default-array-member-rejected.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [3:0] b; logic [3:0] m [0:1];} s_t;
  s_t v;
  logic [3:0] d;
  assign v = '{b: d, default: 4'h3};
  initial d = 4'h7;
  initial begin
    #1;
    $display("got=%h expected=733", {v.b, v.m[0], v.m[1]});
    if ({v.b, v.m[0], v.m[1]} !== 12'h733) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
