// Run: verilator --binary --timing -Wno-fatal --top-module repro assert-null-action-else.sv && ./obj_dir/Vrepro
module repro;
  bit c, q;
  initial begin
    c = 0;
    q = 0;
    // "assert (1'b1);" is a complete assertion, so the else belongs to the if.
    if (c) assert (1'b1); else q = 1;
    $display("got=%b expected=1", q);
    if (q !== 1'b1) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
