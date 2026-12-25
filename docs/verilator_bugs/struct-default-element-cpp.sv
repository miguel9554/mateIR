// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-default-element-cpp.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [7:0] f [0:1]; logic g;} s_t;
  s_t q;
  logic c;
  logic [7:0] b;
  assign q = s_t'{g: c, default: b};
  initial begin
    c = 1;
    b = 8'ha7;
  end
  initial begin
    #1;
    $display("got=%h expected=14f4f", {q.f[0], q.f[1], q.g});
    if ({q.f[0], q.f[1], q.g} !== {8'ha7, 8'ha7, 1'b1}) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
