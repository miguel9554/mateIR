// Run: verilator --binary --timing -Wno-fatal --top-module repro wildcard-import-redeclared.sv && ./obj_dir/Vrepro
package pkg;
  localparam int W = 2;
endpackage

module repro;
  import pkg::*;
  localparam int X = W;  // imports pkg::W into this scope
  localparam int W = 3;  // illegal
  initial begin
    $display("got=accepted, X=%0d W=%0d; expected=compile error", X, W);
    $display("FAIL");
    $finish;
  end
endmodule
