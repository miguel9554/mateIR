interface ii;
    logic a;
    modport reader(input a);
endinterface
module child(ii.reader s);
endmodule

module iface_empty_conn_fail;
    ii s();
    child u(.s());
endmodule
