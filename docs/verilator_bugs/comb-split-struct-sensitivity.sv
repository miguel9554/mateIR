// Run: verilator --binary --timing -Wno-fatal --top-module repro comb-split-struct-sensitivity.sv && ./obj_dir/Vrepro
module repro;
  typedef struct packed {bit [1:0] hi, lo;} digit_t;
  digit_t [1:0] pair;
  bit [1:0] hi, lo;
  always_comb pair[0].hi = hi;
  always_comb begin
    pair[0].lo = lo;
    pair[1] = pair[0] ^ 4'h9;
  end
  initial begin
    hi = 0;
    lo = 1;
    #1;
    hi = 2;  // pair[0] becomes 4'b1001
    #1;
    $display("got=%h expected=0", pair[1]);
    if (pair[1] !== 4'h0) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
