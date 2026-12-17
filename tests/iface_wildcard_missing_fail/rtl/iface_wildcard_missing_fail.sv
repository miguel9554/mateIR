interface ii;
    logic a;
    modport reader(input a);
endinterface
module child(ii.reader s);
endmodule

module iface_wildcard_missing_fail;
    child u(.*);
endmodule
