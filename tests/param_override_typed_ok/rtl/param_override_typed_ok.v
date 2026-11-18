// Legal #() overrides of typed parameters (IEEE 1800-2023 6.19.3, 23.10): an enum-typed
// parameter takes a member of its own enum or an explicit cast, a packed struct parameter takes a
// value of the same struct type.
package pot_ok_pkg;
    typedef enum logic [1:0] {M_A = 2'd0, M_B = 2'd1, M_C = 2'd2} mode_e;
    typedef struct packed {logic [3:0] a; logic [3:0] b;} pair_t;
endpackage

module pot_ok_child import pot_ok_pkg::*; #(
    parameter mode_e M = M_A,
    parameter pair_t P = '{a: 4'h1, b: 4'h2}
) (
    output logic [15:0] y
);
    assign y = {4'h0, 2'b00, M, P} ^ {M, 2'b00, P, 4'h0};
endmodule

module param_override_typed_ok
    import pot_ok_pkg::*;
(
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] u,
    output reg  [15:0] member_o,
    output reg  [15:0] cast_o,
    output reg  [15:0] struct_o,
    output reg  [15:0] pass_o
);
    localparam pair_t PV = '{a: 4'h9, b: 4'h6};
    localparam mode_e MV = M_C;
    wire [15:0] member_w, cast_w, struct_w, pass_w;

    pot_ok_child #(.M(M_B))                i_member (.y(member_w));
    pot_ok_child #(.M(mode_e'(2)))         i_cast   (.y(cast_w));
    pot_ok_child #(.P(PV))                 i_struct (.y(struct_w));
    pot_ok_child #(.M(MV), .P(PV))         i_pass   (.y(pass_w));

    // async reset flops
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            member_o <= 16'h0;
            cast_o   <= 16'h0;
        end else begin
            member_o <= member_w ^ u;
            cast_o   <= cast_w ^ u;
        end
    end

    // flops without reset
    always @(posedge clk) begin
        struct_o <= struct_w ^ u;
        pass_o   <= pass_w ^ u;
    end
endmodule
