package struct_members_driven_ok_pkg;
    typedef struct packed {
        logic [7:0] data;
        logic       valid;
    } rec_t;
endpackage

// Drives every member of its struct output port.
module struct_members_driven_ok_child (
    input  wire                                clk,
    input  wire                                rst_n,
    input  wire [7:0]                          d,
    output struct_members_driven_ok_pkg::rec_t o
);
    reg [7:0] q;
    reg       qv;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) q <= 8'h0;
        else        q <= d;
    end
    always_ff @(posedge clk) qv <= d[0];
    assign o.data  = q;
    assign o.valid = qv;
endmodule

// Takes a whole struct but only reads one member.
module struct_members_driven_ok_sink (
    input  struct_members_driven_ok_pkg::rec_t r,
    output wire [7:0]                          o
);
    assign o = r.data + 8'h1;
endmodule

module struct_members_driven_ok (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] in_data,
    input  wire       in_valid,
    output reg  [7:0] out_data,
    output reg        out_valid
);
    import struct_members_driven_ok_pkg::*;

    rec_t part;        // one assign per member
    rec_t copy;        // whole-struct copy
    rec_t child_rec;   // driven by a child's struct output
    wire [7:0] sunk;

    assign part.data  = in_data;
    assign part.valid = in_valid;
    assign copy = part;

    struct_members_driven_ok_child u_child (
        .clk   (clk),
        .rst_n (rst_n),
        .d     (copy.data),
        .o     (child_rec)
    );
    struct_members_driven_ok_sink u_sink (.r(child_rec), .o(sunk));

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) out_data <= 8'h0;
        else        out_data <= sunk ^ copy.data;
    end
    always_ff @(posedge clk) out_valid <= child_rec.valid & copy.valid;
endmodule
