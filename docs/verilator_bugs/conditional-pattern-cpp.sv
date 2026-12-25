// Run: verilator --binary --timing -Wno-fatal --top-module repro conditional-pattern-cpp.sv && ./obj_dir/Vrepro
module repro;
  typedef logic [7:0] pair_t [0:1];
  typedef struct {pair_t arr; logic flag;} rec_t;
  rec_t p;
  logic sel;
  logic [7:0] a, b;
  assign p = '{arr: sel ? pair_t'{a, b} : pair_t'{b, a}, flag: 1'b0};
  initial begin
    sel = 0;
    a = 8'h12;
    b = 8'h34;
    #1;
    $display("got=%h expected=3412", {p.arr[0], p.arr[1]});
    if ({p.arr[0], p.arr[1]} !== 16'h3412) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
