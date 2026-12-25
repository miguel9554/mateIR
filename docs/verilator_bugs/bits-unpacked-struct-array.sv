// Run: verilator --binary --timing -Wno-fatal --top-module repro bits-unpacked-struct-array.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [2:0] a; logic [4:0] b;} word_t;
  typedef word_t pair_t [0:1];
  pair_t v;
  initial begin
    $display("got=%0d expected=16", $bits(v));
    if ($bits(v) != 16) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
