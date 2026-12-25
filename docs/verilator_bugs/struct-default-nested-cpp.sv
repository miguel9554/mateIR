// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-default-nested-cpp.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [7:0] hi; logic [3:0] lo;} inner_t;
  typedef struct {inner_t member; logic flag;} outer_t;
  outer_t v;
  initial v = '{default: '1};
  initial begin
    #1;
    $display("got=%h expected=1fff", {v.member.hi, v.member.lo, v.flag});
    if ({v.member.hi, v.member.lo, v.flag} !== 13'h1fff) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
