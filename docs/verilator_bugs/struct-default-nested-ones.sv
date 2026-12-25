// Run: verilator --binary --timing -Wno-fatal --top-module repro struct-default-nested-ones.sv && ./obj_dir/Vrepro
module repro;
  typedef struct {logic [7:0] hi; logic [3:0] lo;} inner_t;
  typedef struct {inner_t member; logic flag;} outer_t;
  localparam outer_t VALUE = '{default: '1};
  initial begin
    $display("got=%h expected=1fff", {VALUE.member.hi, VALUE.member.lo, VALUE.flag});
    if ({VALUE.member.hi, VALUE.member.lo, VALUE.flag} !== 13'h1fff) $display("FAIL");
    else $display("PASS");
    $finish;
  end
endmodule
