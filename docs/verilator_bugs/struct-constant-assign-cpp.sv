// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-constant-assign-cpp.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [3:0] b; logic [3:0] m [2];} s_t;
  s_t v;
  assign v = '{b: 4'h3, m: '{4'h3, 4'h3}};
  initial begin
    #1;
    $display("got=%h expected=3", v.m[0]);
    if (v.m[0] !== 4'h3) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
