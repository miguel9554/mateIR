// Run: verilator --binary --timing -Wno-fatal --top-module repro out-of-range-select.sv && ./obj_dir/Vrepro
module repro;
  bit [7:0] r, w;
  int i;
  bit got_bit;
  bit [1:0] got_part;
  initial begin
    i = 8;
    r = 8'hff;
    got_bit = r[i];          // expected 0
    got_part = r[i +: 2];    // expected 00
    w = 8'h00;
    w[i +: 2] = 2'b11;       // expected: no effect
    #1;
    $display("got=%h expected=000", {got_bit, got_part, w});
    if ({got_bit, got_part, w} !== 11'h000) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
