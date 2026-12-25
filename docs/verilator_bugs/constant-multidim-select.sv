// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-multidim-select.sv && ./obj_dir/Vrepro
module repro;
  localparam int M [0:1][0:1] = '{'{11, 12}, '{21, 22}};
  localparam int GOT = M[1][0];
  initial begin
    $display("got=%0d expected=21", GOT);
    if (GOT !== 21) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
