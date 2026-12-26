// Run: verilator --binary --timing -Wno-fatal --top-module repro signed-output-zero-extended.sv && ./obj_dir/Vrepro
module repro;
  function automatic void f(output logic signed [3:0] o);
    o = -4'sd3;
  endfunction
  task automatic t(output logic signed [3:0] o);
    o = -4'sd3;
  endtask
  logic [7:0] by_function, by_task;
  initial begin
    f(by_function);
    t(by_task);
    #1;
    $display("got=%h %h expected=fd fd (signed output copied to a wider unsigned variable)", by_function, by_task);
    if ({by_function, by_task} !== 16'hfdfd) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
