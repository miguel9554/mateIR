// Run: verilator --binary --timing -Wno-fatal --top-module repro recursive-package-function.sv && ./obj_dir/Vrepro
package pkg;
  function automatic int sum(input int n);
    if (n == 0) return 0;
    return n + sum(n - 1);
  endfunction
endpackage

module repro;
  int n, got;
  initial begin
    n = 6;
    #1;
    got = pkg::sum(n);
    $display("got=%0d expected=21", got);
    if (got !== 21) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
