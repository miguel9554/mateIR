// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-function-inside-range.sv && ./obj_dir/Vrepro
module repro;
  function automatic int classify(input int value);
    case (value) inside
      [6:10]: return 1;
      default: return 0;
    endcase
  endfunction
  localparam int GOT = classify(8);
  initial begin
    $display("got=%0d expected=1", GOT);
    if (GOT !== 1) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
