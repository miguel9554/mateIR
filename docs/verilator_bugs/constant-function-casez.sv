// Run: verilator --binary --timing -Wno-fatal --top-module repro constant-function-casez.sv && ./obj_dir/Vrepro
module repro;
  function automatic int f_casez(input logic [3:0] x);
    casez (x)
      4'b10??: return 1;
      default: return 0;
    endcase
  endfunction
  function automatic int f_casex(input logic [3:0] x);
    casex (x)
      4'b1??0: return 1;
      default: return 0;
    endcase
  endfunction
  function automatic int f_inside(input logic [3:0] x);
    case (x) inside
      4'b10??: return 1;
      default: return 0;
    endcase
  endfunction
  localparam int Z = f_casez(4'b1010);
  localparam int X = f_casex(4'b1010);
  localparam int I = f_inside(4'b1010);
  initial begin
    $display("got=%0d%0d%0d expected=111 (casez, casex, case inside)", Z, X, I);
    if (Z !== 1 || X !== 1 || I !== 1) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
