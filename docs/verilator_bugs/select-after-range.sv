// Run: verilator --binary --timing -Wno-fatal --top-module repro select-after-range.sv && ./obj_dir/Vrepro
module repro;
  logic [3:0][3:0] v;
  logic [3:0] g;
  initial begin
    v = 16'h1234;
    g = v[2:1][1];  // illegal: nothing may follow a part-select
    $display("got=accepted, g=%h; expected=compile error", g);
    $display("FAIL");
    $finish;
  end
endmodule
