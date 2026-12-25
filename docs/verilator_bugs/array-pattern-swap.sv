// Run: verilator --binary --timing -Wno-fatal --top-module repro array-pattern-swap.sv && ./obj_dir/Vrepro
module repro;
  logic [7:0] q [0:1];
  initial begin
    q = '{8'h91, 8'ha7};
    q = '{q[1], q[0]};
    #1;
    $display("got=%h expected=a791", {q[0], q[1]});
    if ({q[0], q[1]} !== 16'ha791) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
