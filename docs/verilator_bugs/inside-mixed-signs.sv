// Run: verilator --binary --timing -Wno-fatal --top-module repro inside-mixed-signs.sv && ./obj_dir/Vrepro
module repro;
  logic signed [7:0] value;
  bit as_operator, as_case;
  initial begin
    value = -1;
    as_operator = value inside {-1, 4'd3};
    case (value) inside
      -1, 4'd3: as_case = 1;
      default: as_case = 0;
    endcase
    $display("got operator=%b case=%b expected=equal", as_operator, as_case);
    if (as_operator !== as_case) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
