// Run: verilator --binary --timing -Wno-fatal --top-module repro enum-output-argument-rejected.sv && ./obj_dir/Vrepro
module repro;
  typedef enum logic [2:0] {E0, E1, E2, E3} e_t;
  task automatic t(output e_t o);
    o = E3;
  endtask
  logic [6:0] wide;
  initial begin
    t(wide);
    #1;
    $display("got=%h expected=03", wide);
    if (wide !== 7'h03) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
