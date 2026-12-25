// Run: verilator --binary --timing -Wno-fatal --top-module repro int-typedef-packed-dimension.sv && ./obj_dir/Vrepro
module repro;
  typedef int word_t;
  word_t [1:0] v;  // illegal
  initial begin
    $display("got=accepted, $bits=%0d; expected=compile error", $bits(v));
    $display("FAIL");
    $finish;
  end
endmodule
