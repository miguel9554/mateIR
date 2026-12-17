interface ii;
    logic a;
    modport reader(input a);
endinterface
module child(ii.reader s);
endmodule

module iface_implicit_missing_fail;
    child u(.s);
endmodule
