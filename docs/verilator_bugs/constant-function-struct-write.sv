// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-function-struct-write.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {int member;} rec_t;
  function automatic int compute(input int value);
    rec_t p;
    p.member = value;
    return p.member;
  endfunction
  localparam int GOT = compute(11);
  initial begin
    $display("got=%0d expected=11", GOT);
    if (GOT !== 11) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
