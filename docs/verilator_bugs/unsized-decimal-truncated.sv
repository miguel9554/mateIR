// Run: verilator --binary --timing -Wno-fatal --top-module repro unsized-decimal-truncated.sv && ./obj_dir/Vrepro
module repro;
  localparam longint P = 4294967296;
  initial begin
    $display("got=%0d expected=4294967296", P);
    if (P !== 64'h1_0000_0000) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
